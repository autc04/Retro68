#include "Core/GraphEval.h"

#include "Core/Expr.h"
#include "Core/Journal.h"

#include <algorithm>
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

[[noreturn]] static void unknown(std::string message, yy::location loc,
                                 SymId sym = noSym)
{
    throw UnknownValue(std::move(message), std::move(loc), sym);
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

std::int32_t declaredStringBits(SimpleType type, std::int32_t declared,
                                std::uint64_t maxBits, yy::location loc)
{
    if(declared < 0)
        fail("negative string length", loc);

    std::uint64_t effective = static_cast<std::uint32_t>(declared);
    switch(type)
    {
        case SimpleType::PString:
            effective = std::min<std::uint64_t>(effective, 255);
            break;
        case SimpleType::WString:
            effective = std::min<std::uint64_t>(effective, 65535);
            break;
        default:
            break;
    }

    std::uint64_t bits =
        (effective + GraphEvaluator::stringPrefixBits(type) / 8) * 8;
    if(bits > maxBits)
        fail("string length exceeds the resource size limit", loc);
    if(bits > static_cast<std::uint64_t>(
                  std::numeric_limits<std::int32_t>::max()))
        fail("string length out of range", loc);
    return static_cast<std::int32_t>(bits);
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
            std::optional<Value> value = evaluate(equationId);
            if(!value)
                continue;   // try the next equation

            Sym& sym = inst.syms[id];
            journal.recordSym(id, sym);
            sym.value = std::move(*value);
            sym.state = SymState::Known;
            enqueueNeighbors(id);
            return;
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
            throw UnknownValue("value is not determined", sym.loc, id);
    }
    throw std::logic_error("unreachable");
}

std::optional<Value> GraphEvaluator::read(SymId id) const
{
    const Sym& sym = inst.syms[id];
    switch(sym.state)
    {
        case SymState::Known:
            return sym.value;

        case SymState::Failed:
            throw EvalError("value could not be computed", sym.loc);

        case SymState::Unknown:
            return std::nullopt;
    }
    throw std::logic_error("unreachable");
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

    return evaluate(id);
}

std::optional<Value> GraphEvaluator::evaluate(EquationId equationId)
{
    const Equation& equation = inst.equations[equationId];
    const yy::location& loc = equation.loc;
    const auto op = [&](std::uint32_t i) -> std::optional<Value>
    {
        return read(operandAt(inst, equation, i));
    };
    const auto opInt = [&](std::uint32_t i) -> std::optional<std::int32_t>
    {
        std::optional<Value> value = op(i);
        if(!value)
            return std::nullopt;
        return toInt(*value, loc);
    };

    return std::visit(
        [&](const auto& data) -> std::optional<Value>
        {
            using T = std::decay_t<decltype(data)>;

            if constexpr(std::is_same_v<T, CConstant>)
                return data.value;

            else if constexpr(std::is_same_v<T, CBinary>)
            {
                std::optional<Value> a = op(1);
                std::optional<Value> b = op(2);
                if(!a || !b)
                    return std::nullopt;
                return applyBinary(data.op, std::move(*a), std::move(*b), loc);
            }

            else if constexpr(std::is_same_v<T, CUnary>)
            {
                std::optional<Value> value = op(1);
                if(!value)
                    return std::nullopt;
                return applyUnary(data.op, std::move(*value), loc);
            }

            else if constexpr(std::is_same_v<T, CPeek>)
            {
                std::optional<std::int32_t> address = opInt(1);
                std::optional<std::int32_t> offset = opInt(2);
                std::optional<std::int32_t> width = opInt(3);
                if(!address || !offset || !width)
                    return std::nullopt;

                // The bit source reads layout state that is not in the operand
                // list. It stops at the first undetermined sym; record that one
                // so the peek is retried when it becomes known. The next
                // attempt records the next blocking sym, and so on.
                try
                {
                    return Value{bits.readBits(
                        static_cast<std::int64_t>(*address) + *offset, *width,
                        loc)};
                }
                catch(const UnknownValue& e)
                {
                    if(e.sym.valid())
                        journal.addDependency(equationId, e.sym);
                    return std::nullopt;
                }
            }

            else if constexpr(std::is_same_v<T, CFillSize>)
            {
                std::optional<std::int32_t> count = opInt(1);
                if(!count)
                    return std::nullopt;
                if(*count < 0)
                    fail("negative fill count", loc);
                return Value{int32Value(
                    static_cast<std::uint64_t>(static_cast<std::uint32_t>(*count))
                        * static_cast<std::uint32_t>(data.unitBits),
                    loc)};
            }

            else if constexpr(std::is_same_v<T, CAlignSize>)
            {
                if(data.boundaryBits <= 0)
                    fail("invalid alignment", loc);
                std::optional<std::int32_t> start = opInt(1);
                if(!start)
                    return std::nullopt;
                std::uint64_t position = static_cast<std::uint32_t>(*start);
                std::uint64_t boundary =
                    static_cast<std::uint32_t>(data.boundaryBits);
                std::uint64_t pad = (boundary - position % boundary) % boundary;
                return Value{int32Value(pad, loc)};
            }

            else if constexpr(std::is_same_v<T, CStringSize>)
            {
                std::optional<Value> content = op(1);
                if(!content)
                    return std::nullopt;

                std::string prepared =
                    normalizeString(data.type, toString(*content, loc), -1, loc);
                std::uint64_t bits =
                    static_cast<std::uint64_t>(prepared.size()) * 8
                    + stringPrefixBits(data.type);
                return Value{int32Value(bits, loc)};
            }

            else if constexpr(std::is_same_v<T, CDeclaredStringSize>)
            {
                std::optional<std::int32_t> declared = opInt(1);
                if(!declared)
                    return std::nullopt;
                return Value{
                    declaredStringBits(data.type, *declared, inst.maxBits, loc)};
            }

            else if constexpr(std::is_same_v<T, CDeclaredWidth>)
            {
                // A self-referential width has no unique value and stays
                // unknown; the Rez driver falls back to the content length
                // once the graph has settled.
                std::optional<std::int32_t> width = opInt(1);
                if(!width)
                    return std::nullopt;
                if(*width < 0)
                    fail("negative string length", loc);
                return Value{*width};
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

std::string GraphEvaluator::normalizeString(SimpleType type, std::string str,
                                            int declared,
                                            yy::location loc) const
{
    if(declared < 0)
        declared = -1;

    if(declared >= 0)
    {
        // pstring/wstring cap their content; do not pad beyond the cap.
        std::size_t effective = static_cast<std::size_t>(declared);
        if(type == SimpleType::PString)
            effective = std::min<std::size_t>(effective, 255);
        else if(type == SimpleType::WString)
            effective = std::min<std::size_t>(effective, 65535);

        std::uint64_t totalBits =
            (static_cast<std::uint64_t>(effective) + stringPrefixBits(type) / 8)
            * 8;
        if(totalBits > inst.maxBits)
            fail("string length exceeds the resource size limit", std::move(loc));

        if(effective < str.size())
            str.erase(str.begin() + effective, str.end());
        else
            str.append(effective - str.size(), '\0');
    }

    switch(type)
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

    return normalizeString(data.type, std::move(str), declared, node.loc);
}
