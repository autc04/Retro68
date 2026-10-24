#include "Core/GraphEval.h"

#include "Core/Expr.h"
#include "Core/Journal.h"

#include <cassert>
#include <limits>
#include <type_traits>
#include <utility>
#include <variant>

// ---------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------

[[noreturn]] static void fail(std::string message, yy::location loc)
{
    throw EvalError(std::move(message), std::move(loc));
}

[[noreturn]] static void unknown(std::string message, yy::location loc)
{
    throw UnknownValue(std::move(message), std::move(loc));
}

static const StringFieldData& stringData(const Node& node)
{
    if(const auto *data = std::get_if<StringFieldData>(&node.payload))
        return *data;
    fail("expected a string field node", node.loc);
}

// The nth operand of an equation, as a sym. Out-of-range operands mean the
// equation was built incorrectly; report it as an evaluation failure rather
// than reading past the operand run.
static SymId operandAt(const ResourceInstance& inst, const Equation& equation,
                       std::uint32_t i)
{
    if(i >= equation.operands.count)
        fail("malformed equation", equation.loc);
    return inst.operands[equation.operands[i]];
}

// The current equation set is forward-only: it produces operands[0].
static bool solvesFor(const ResourceInstance& inst, const Equation& equation,
                      SymId query)
{
    return !equation.operands.empty()
           && inst.operands[equation.operands[0]] == query;
}

static std::int32_t int32Value(std::uint64_t value, yy::location loc)
{
    if(value > static_cast<std::uint64_t>(
                   std::numeric_limits<std::int32_t>::max()))
        fail("layout size overflow", std::move(loc));
    return static_cast<std::int32_t>(value);
}

// ---------------------------------------------------------------------------
// GraphEvaluator
// ---------------------------------------------------------------------------

void GraphEvaluator::apply(std::span<const SymId> pending)
{
    for(SymId id : pending)
    {
        if(!id.valid() || id.value >= inst.syms.size())
            continue;

        if(inst.syms[id].state == SymState::Unknown)
            worklist.push_back(id);
        else
            enqueueNeighbors(id);   // changed outside the evaluator
    }

    while(!worklist.empty())
    {
        SymId id = worklist.back();
        worklist.pop_back();
        evaluateSym(id);
    }
}

void GraphEvaluator::enqueue(SymId id)
{
    if(!id.valid() || id.value >= inst.syms.size())
        return;
    if(inst.syms[id].state != SymState::Unknown)
        return;
    worklist.push_back(id);
}

// A sym changed state: every other operand of every incident equation may now
// be computable. Today that only matters for the equations that produce those
// operands; once inversion exists it covers them too.
void GraphEvaluator::enqueueOperands(const Equation& equation)
{
    for(std::uint32_t i = 0; i < equation.operands.count; ++i)
        enqueue(inst.operands[equation.operands[i]]);
}

void GraphEvaluator::enqueueNeighbors(SymId id)
{
    for(IncidenceId incidence = inst.syms[id].incidences; incidence.valid();
        incidence = inst.incidences[incidence].next)
        enqueueOperands(inst.equations[inst.incidences[incidence].equation]);
}

void GraphEvaluator::evaluateSym(SymId id)
{
    if(inst.syms[id].state != SymState::Unknown)
        return;

    for(IncidenceId incidence = inst.syms[id].incidences; incidence.valid();
        incidence = inst.incidences[incidence].next)
    {
        EquationId equationId = inst.incidences[incidence].equation;
        const Equation& equation = inst.equations[equationId];
        if(!solvesFor(inst, equation, id))
            continue;

        try
        {
            Value value = evaluate(equation);
            Sym& sym = inst.syms[id];
            journal.recordSym(id, sym);
            sym.value = std::move(value);
            sym.state = SymState::Known;
            enqueueNeighbors(id);
            return;
        }
        catch(UnknownValue&)
        {
            // Not enough information from this equation; try the next one.
        }
        catch(EvalError&)
        {
            Sym& sym = inst.syms[id];
            journal.recordSym(id, sym);
            sym.state = SymState::Failed;
            enqueueNeighbors(id);
            return;
        }
    }
}

Value GraphEvaluator::force(SymId id)
{
    assert(journal.pending().empty());

    const Sym& sym = inst.syms[id];
    switch(sym.state)
    {
        case SymState::Known:
            return sym.value;

        case SymState::Failed:
            throw EvalError("value could not be computed", sym.loc);

        case SymState::Unknown:
            explainUnknown(id);
    }
    throw std::logic_error("unreachable");
}

Value GraphEvaluator::read(SymId id) const
{
    const Sym& sym = inst.syms[id];
    switch(sym.state)
    {
        case SymState::Known:
            return sym.value;

        case SymState::Failed:
            throw EvalError("value could not be computed", sym.loc);

        case SymState::Unknown:
            throw UnknownValue("value is not determined", sym.loc);
    }
    throw std::logic_error("unreachable");
}

// The graph is settled, so an unknown sym cannot be produced. Re-evaluating its
// equations without mutating anything recovers the reason for the diagnostic.
[[noreturn]] void GraphEvaluator::explainUnknown(SymId id)
{
    const Sym& sym = inst.syms[id];
    std::string reason;

    for(IncidenceId incidence = sym.incidences; incidence.valid();
        incidence = inst.incidences[incidence].next)
    {
        EquationId equationId = inst.incidences[incidence].equation;
        const Equation& equation = inst.equations[equationId];
        if(!solvesFor(inst, equation, id))
            continue;

        try
        {
            (void)evaluate(equation);
        }
        catch(UnknownValue& e)
        {
            reason = e.what();
        }
        catch(EvalError&)
        {
            // A settled graph cannot turn a failure into a value; the sym
            // would be Failed, not Unknown.
            throw;
        }
    }

    if(reason.empty())
        unknown("value is not determined", sym.loc);
    throw UnknownValue(reason, sym.loc);
}

std::int32_t GraphEvaluator::forceInt(SymId id)
{
    return toInt(force(id), inst.syms[id].loc);
}

std::optional<Value> GraphEvaluator::tryEvaluate(EquationId id, SymId query)
{
    const Equation& equation = inst.equations[id];
    if(!solvesFor(inst, equation, query))
        return std::nullopt;   // this equation only produces its first operand

    try
    {
        return evaluate(equation);
    }
    catch(UnknownValue&)
    {
        return std::nullopt;
    }
}

Value GraphEvaluator::evaluate(const Equation& equation)
{
    const yy::location& loc = equation.loc;
    const auto op = [&](std::uint32_t i)
    {
        return read(operandAt(inst, equation, i));
    };
    const auto opInt = [&](std::uint32_t i)
    {
        return toInt(op(i), loc);
    };

    return std::visit(
        [&](const auto& data) -> Value
        {
            using T = std::decay_t<decltype(data)>;

            if constexpr(std::is_same_v<T, CConstant>)
                return data.value;

            else if constexpr(std::is_same_v<T, CBinary>)
                return applyBinary(data.op, op(1), op(2), loc);

            else if constexpr(std::is_same_v<T, CUnary>)
                return applyUnary(data.op, op(1), loc);

            else if constexpr(std::is_same_v<T, CPeek>)
            {
                std::int32_t address = opInt(1);
                std::int32_t offset = opInt(2);
                std::int32_t width = opInt(3);
                return Value{bits.readBits(
                    static_cast<std::int64_t>(address) + offset, width, loc)};
            }

            else if constexpr(std::is_same_v<T, CFillSize>)
            {
                std::int32_t count = opInt(1);
                if(count < 0)
                    fail("negative fill count", loc);
                return Value{int32Value(
                    static_cast<std::uint64_t>(static_cast<std::uint32_t>(count))
                        * static_cast<std::uint32_t>(data.unitBits),
                    loc)};
            }

            else if constexpr(std::is_same_v<T, CAlignSize>)
            {
                if(data.boundaryBits <= 0)
                    fail("invalid alignment", loc);
                std::uint64_t position = static_cast<std::uint32_t>(opInt(1));
                std::uint64_t boundary =
                    static_cast<std::uint32_t>(data.boundaryBits);
                std::uint64_t pad = (boundary - position % boundary) % boundary;
                return Value{int32Value(pad, loc)};
            }

            else if constexpr(std::is_same_v<T, CStringSize>)
            {
                if(equation.operands.count < 2)
                    unknown("string value is not available", loc);

                const Node& node = inst.nodes[data.node];
                const StringFieldData& field = stringData(node);
                std::string content = toString(op(1), loc);
                std::int32_t declared = equation.operands.count > 2
                                            ? opInt(2)
                                            : -1;
                std::string prepared = normalizeString(
                    field, std::move(content), declared, loc);
                std::uint64_t bits =
                    static_cast<std::uint64_t>(prepared.size()) * 8
                    + stringPrefixBits(field.type);
                return Value{int32Value(bits, loc)};
            }

            else if constexpr(std::is_same_v<T, CDeclaredWidth>)
            {
                // Self-referential widths (the ppat idiom) currently stall as
                // Unknown; the content-length fallback awaits a cycle-aware
                // design.
                std::int32_t width = opInt(1);
                if(width < 0)
                    fail("negative string length", loc);
                return Value{width};
            }
        },
        equation.data);
}

std::uint64_t GraphEvaluator::startOf(NodeId node)
{
    return static_cast<std::uint32_t>(forceInt(inst.nodes[node].start));
}

std::uint64_t GraphEvaluator::endOf(NodeId node)
{
    if(!inst.nodes[node].end.valid())
        unknown("end position is not anchored", inst.nodes[node].loc);
    return static_cast<std::uint32_t>(forceInt(inst.nodes[node].end));
}

std::uint64_t GraphEvaluator::sizeOf(NodeId node)
{
    return static_cast<std::uint32_t>(forceInt(inst.nodes[node].size));
}

unsigned GraphEvaluator::stringPrefixBits(SimpleType type)
{
    switch(type)
    {
        case SimpleType::PString: return 8;
        case SimpleType::WString: return 16;
        default: return 0;
    }
}

std::string GraphEvaluator::normalizeString(const StringFieldData& data,
                                            std::string str, int declared,
                                            yy::location loc) const
{
    if(declared < 0)
        declared = -1;

    if(declared >= 0)
    {
        // pstring/wstring cap their content; do not pad beyond the cap.
        std::size_t effective = static_cast<std::size_t>(declared);
        if(data.type == SimpleType::PString)
            effective = std::min<std::size_t>(effective, 255);
        else if(data.type == SimpleType::WString)
            effective = std::min<std::size_t>(effective, 65535);

        std::uint64_t totalBits =
            (static_cast<std::uint64_t>(effective) + stringPrefixBits(data.type) / 8)
            * 8;
        if(totalBits > inst.maxBits)
            fail("string length exceeds the resource size limit", std::move(loc));

        if(effective < str.size())
            str.erase(str.begin() + effective, str.end());
        else
            str.append(effective - str.size(), '\0');
    }

    switch(data.type)
    {
        case SimpleType::PString:
            if(str.size() > 255)
                str.erase(str.begin() + 255, str.end());
            break;
        case SimpleType::WString:
            if(str.size() > 65535)
                str.erase(str.begin() + 65535, str.end());
            break;
        case SimpleType::CString:
            if(declared >= 0)
            {
                if(str.empty())
                {
                    // A zero-length cstring has no terminator.
                }
                else
                    str.back() = '\0';
            }
            else if(str.empty() || str.back() != '\0')
                str.push_back('\0');
            break;
        default:
            break;
    }

    return str;
}

std::string GraphEvaluator::prepareString(NodeId nodeId)
{
    const Node& node = inst.nodes[nodeId];
    const StringFieldData& data = stringData(node);
    if(!data.value.valid())
        unknown("string value is not available", node.loc);
    std::string str = toString(force(data.value), node.loc);

    std::int32_t declared = -1;
    if(data.declared.valid())
        declared = forceInt(data.declared);

    return normalizeString(data, std::move(str), declared, node.loc);
}
