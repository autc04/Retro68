#include "Core/GraphEval.h"

#include "Core/Expr.h"
#include "Core/Journal.h"

#include <algorithm>
#include <cassert>
#include <limits>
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

// A value as it appears in a contradiction message.
static std::string showValue(const Value& value)
{
    if(isInt(value))
        return std::to_string(asInt(value));
    return "\"" + asString(value) + "\"";
}

static const StringFieldData& stringData(const Node& node)
{
    if(const auto *data = std::get_if<StringFieldData>(&node.payload))
        return *data;
    fail("expected a string field node", node.loc);
}

static std::int32_t int32Value(std::uint64_t value, yy::location loc)
{
    if(value > static_cast<std::uint64_t>(
                   std::numeric_limits<std::int32_t>::max()))
        fail("layout size overflow", std::move(loc));
    return static_cast<std::int32_t>(value);
}

// One factor of a product, or nothing when the product is not an exact multiple
// of the other factor. Reversing multiplication assumes the original product
// did not overflow, so a quotient outside the 32-bit range is not a candidate.
static std::optional<Value> exactFactor(const Value& product,
                                        const Value& factor)
{
    if(!isInt(product) || !isInt(factor))
        return std::nullopt;

    std::int64_t p = asInt(product);
    std::int64_t f = asInt(factor);
    if(f == 0 || p % f != 0)
        return std::nullopt;

    std::int64_t q = p / f;
    if(q < std::numeric_limits<std::int32_t>::min()
       || q > std::numeric_limits<std::int32_t>::max())
        return std::nullopt;
    return Value{static_cast<std::int32_t>(q)};
}

// The dividend of a quotient, or nothing when the guess is not representative.
// Division truncates, so `quotient * divisor` is only one of several dividends
// that would produce the quotient; reversing therefore assumes the original
// division was exact, and the candidate is confirmed by dividing it back.
static std::optional<Value> exactDividend(const Value& quotient,
                                          const Value& divisor,
                                          const yy::location& loc)
{
    if(!isInt(quotient) || !isInt(divisor))
        return std::nullopt;

    std::int64_t q = asInt(quotient);
    std::int64_t d = asInt(divisor);
    if(d == 0)
        return std::nullopt;

    std::int64_t product = q * d;
    if(product < std::numeric_limits<std::int32_t>::min()
       || product > std::numeric_limits<std::int32_t>::max())
        return std::nullopt;

    Value dividend{static_cast<std::int32_t>(product)};
    if(asInt(applyBinary(BinOp::Div, dividend, divisor, loc)) != q)
        return std::nullopt;
    return dividend;
}

std::int32_t declaredStringBits(SimpleType type, std::int32_t declared,
                                std::uint64_t maxBits, yy::location loc)
{
    if(declared < 0)
        fail("negative string length", loc);

    std::uint64_t effective = static_cast<std::uint32_t>(declared);
    switch(type)
    {
        case SimpleType::String:
            if(declared < 1)
                fail("String out of range (" + std::to_string(declared)
                         + ") should be 1<=n<=2147483647",
                     loc);
            break;
        case SimpleType::CString:
            if(declared < 1)
                fail("Cstring out of range (" + std::to_string(declared)
                         + ") should be 1<=n<=2147483647",
                     loc);
            break;
        case SimpleType::PString:
            if(declared < 1 || declared > 255)
                fail("Pstring out of range (" + std::to_string(declared)
                         + ") should be 1<=n<=255",
                     loc);
            break;
        case SimpleType::WString:
            if(declared < 1 || declared > 65535)
                fail("Wstring out of range (" + std::to_string(declared)
                         + ") should be 1<=n<=65535",
                     loc);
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

void GraphEvaluator::apply(std::span<const EquationId> pending)
{
    for(EquationId id : pending)
        worklist.push_back(id);

    // A failed evaluation aborts the current branch. Its caller may roll back
    // the equations that are still queued, so never evaluate a stale id: drop
    // the rest of the work before propagating.
    try
    {
        while(!worklist.empty())
        {
            EquationId id = worklist.back();
            worklist.pop_back();
            evaluateEquation(id);
        }
    }
    catch(...)
    {
        worklist.clear();
        throw;
    }
}

void GraphEvaluator::enqueueIncidentEquations(SymId id)
{
    for(IncidenceId incidence = inst.syms[id].incidences; incidence.valid();
        incidence = inst.incidences[incidence].next)
        worklist.push_back(inst.incidences[incidence].equation);
}

// Evaluate one equation from its operand values and write back what it derives.
// The equation owns the decision of what it can produce; nothing is attributed
// to a particular sym.
//
// A derived value for an operand that is already known is a consistency check:
// the equation must reproduce the known value, otherwise the relation does not
// hold. This is the single place where contradictions are detected, so bodies
// derive values without inspecting the target's state.
void GraphEvaluator::evaluateEquation(EquationId equationId)
{
    const Equation& equation = inst.equations[equationId];
    std::uint32_t count = equation.operands.count;

    std::vector<const Value*> in(count, nullptr);
    std::vector<std::optional<Value>> out(count);

    for(std::uint32_t i = 0; i < count; ++i)
    {
        SymId sym = inst.operands[equation.operands[i]];
        if(inst.syms[sym].state == SymState::Known)
            in[i] = &inst.syms[sym].value;
    }

    try
    {
        tryEvaluate(equation.data, in, out, equation.loc);
    }
    catch(const UnknownValue& e)
    {
        // The bit source stopped at a sym it could not read yet. That sym is
        // this equation's hidden dependency; the incidence retries it later.
        if(e.sym.valid())
            journal.addDependency(equationId, e.sym);
        return;
    }

    for(std::uint32_t i = 0; i < count; ++i)
    {
        if(!out[i])
            continue;

        SymId symId = inst.operands[equation.operands[i]];
        Sym& sym = inst.syms[symId];
        if(sym.state == SymState::Known)
        {
            if(sym.value != *out[i])
                fail("contradiction: operand " + std::to_string(i) + " is "
                         + showValue(sym.value) + ", but the equation implies "
                         + showValue(*out[i]),
                     equation.loc);
            continue;
        }

        journal.recordSym(symId, sym);
        sym.value = std::move(*out[i]);
        sym.state = SymState::Known;
        enqueueIncidentEquations(symId);
    }
}

Value GraphEvaluator::force(SymId id)
{
    assert(journal.pendingEquations().empty());

    const Sym& sym = inst.syms[id];
    if(sym.state == SymState::Known)
        return sym.value;
    throw UnknownValue("value is not determined", sym.loc, id);
}

std::int32_t GraphEvaluator::forceInt(SymId id)
{
    return toInt(force(id), inst.syms[id].loc);
}

void GraphEvaluator::tryEvaluate(const EquationData& data,
                                 std::span<const Value* const> in,
                                 std::span<std::optional<Value>> out,
                                 const yy::location& loc)
{
    std::visit([&](const auto& kind) { tryEvaluate(kind, in, out, loc); }, data);
}

// ---------------------------------------------------------------------------
// Equation kinds
//
// Each body derives what the operand values determine, whether or not the
// target operand is already known; evaluateEquation compares a derived value
// with the known one. Add, Sub, and the unary operations also derive their
// inputs; the other kinds derive operands[0] only.
// ---------------------------------------------------------------------------

void GraphEvaluator::tryEvaluate(const CConstant& data,
                                 std::span<const Value* const>,
                                 std::span<std::optional<Value>> out,
                                 const yy::location&)
{
    out[0] = data.value;
}

void GraphEvaluator::tryEvaluate(const CRange& data,
                                 std::span<const Value* const> in,
                                 std::span<std::optional<Value>>,
                                 const yy::location& loc)
{
    // operands: [a]. No result: the equation only fails the branch.
    if(!in[0])
        return;

    std::int32_t value = toInt(*in[0], loc);
    if(value < data.lo || value > data.hi)
        fail("value " + std::to_string(value) + " is outside "
                 + std::to_string(data.lo) + ".." + std::to_string(data.hi),
             loc);
}

void GraphEvaluator::tryEvaluate(const CBinary& data,
                                 std::span<const Value* const> in,
                                 std::span<std::optional<Value>> out,
                                 const yy::location& loc)
{
    // Add, Sub, and Mul are invertible. Wrapping 32-bit arithmetic is total
    // for Add and Sub, so any operand follows from the other two and the
    // inverse directions double as checks. Mul only reverses through an exact
    // quotient, assuming the product did not overflow; that is a guess, so a
    // factor is only derived while it is still unknown and never used to
    // check a known one. Div reverses only the dividend, from an exact product;
    // the divisor never follows, since many values produce the same quotient.
    // The remaining operators are computed forward and checked.
    switch(data.op)
    {
        case BinOp::Add:
            if(in[1] && in[2])
                out[0] = applyBinary(BinOp::Add, *in[1], *in[2], loc);
            if(in[0] && in[2])
                out[1] = applyBinary(BinOp::Sub, *in[0], *in[2], loc);
            if(in[0] && in[1])
                out[2] = applyBinary(BinOp::Sub, *in[0], *in[1], loc);
            return;

        case BinOp::Sub:
            if(in[1] && in[2])
                out[0] = applyBinary(BinOp::Sub, *in[1], *in[2], loc);
            if(in[0] && in[2])
                out[1] = applyBinary(BinOp::Add, *in[0], *in[2], loc);
            if(in[0] && in[1])
                out[2] = applyBinary(BinOp::Sub, *in[1], *in[0], loc);
            return;

        case BinOp::Mul:
            if(in[1] && in[2])
                out[0] = applyBinary(BinOp::Mul, *in[1], *in[2], loc);
            if(!in[1] && in[0] && in[2])
                if(auto factor = exactFactor(*in[0], *in[2]))
                    out[1] = std::move(*factor);
            if(!in[2] && in[0] && in[1])
                if(auto factor = exactFactor(*in[0], *in[1]))
                    out[2] = std::move(*factor);
            return;

        case BinOp::Div:
            if(in[1] && in[2])
                out[0] = applyBinary(BinOp::Div, *in[1], *in[2], loc);
            if(!in[1] && in[0] && in[2])
                if(auto dividend = exactDividend(*in[0], *in[2], loc))
                    out[1] = std::move(*dividend);
            return;

        default:
            if(in[1] && in[2])
                out[0] = applyBinary(data.op, *in[1], *in[2], loc);
            return;
    }
}

void GraphEvaluator::tryEvaluate(const CUnary& data,
                                 std::span<const Value* const> in,
                                 std::span<std::optional<Value>> out,
                                 const yy::location& loc)
{
    // Neg and Complement are involutions: the input follows from the output by
    // the same operation.
    if(in[1])
        out[0] = applyUnary(data.op, *in[1], loc);
    if(in[0])
        out[1] = applyUnary(data.op, *in[0], loc);
}

void GraphEvaluator::tryEvaluate(const CPeek&,
                                 std::span<const Value* const> in,
                                 std::span<std::optional<Value>> out,
                                 const yy::location& loc)
{
    if(!in[1] || !in[2] || !in[3])
        return;

    std::int32_t width = toInt(*in[3], loc);
    if(width < 1 || width > 32)
        fail("peek width out of range", loc);

    std::int32_t address = toInt(*in[1], loc);
    std::int32_t offset = toInt(*in[2], loc);

    // Peek reads raw bits and sign-extends from the requested width.
    std::int32_t raw = bits.readBits(
        static_cast<std::int64_t>(address) + offset, width, loc);
    std::int32_t value = signExtend(static_cast<std::uint32_t>(raw),
                                    static_cast<unsigned>(width));

    out[0] = Value{value};
}

void GraphEvaluator::tryEvaluate(const CFieldValue& data,
                                 std::span<const Value* const> in,
                                 std::span<std::optional<Value>> out,
                                 const yy::location& loc)
{
    // operands: [stored, value, width]
    if(!in[2])
        return;

    std::int32_t width = toInt(*in[2], loc);
    if(width < 1 || width > 32)
        fail("field width out of range", loc);
    std::uint32_t mask =
        width >= 32 ? std::uint32_t{0xFFFFFFFFu}
                    : ((std::uint32_t{1} << width) - 1);

    // Unfold: the field value from the stored pattern. This is only a
    // definition when the schema supplies no value; with one, the field value
    // wins and the folded pattern is checked. `unsigned` only changes how the
    // pattern is displayed, so folding is many-to-one and unfolding must not
    // be used to second-guess a known schema value.
    if(!in[1])
    {
        if(!in[0])
            return;
        std::uint32_t stored = static_cast<std::uint32_t>(toInt(*in[0], loc));
        out[1] = Value{data.isUnsigned
                           ? static_cast<std::int32_t>(stored & mask)
                           : signExtend(stored & mask,
                                        static_cast<unsigned>(width))};
        return;
    }

    // Fold: the stored pattern from the schema value, range-checked. The
    // applier compares it with a known stored pattern.
    std::int32_t value = toInt(*in[1], loc);
    std::int64_t minimum = -(std::int64_t{1} << (width - 1));
    std::int64_t maximum = (std::int64_t{1} << width) - 1;
    if(value < minimum || value > maximum)
        fail("the value " + std::to_string(value) + " is too big to fit in "
                 + std::to_string(width) + " bits",
             loc);

    out[0] = Value{signExtend(static_cast<std::uint32_t>(value) & mask,
                              static_cast<unsigned>(width))};
}

void GraphEvaluator::tryEvaluate(const CFillSize& data,
                                 std::span<const Value* const> in,
                                 std::span<std::optional<Value>> out,
                                 const yy::location& loc)
{
    if(!in[1])
        return;

    std::int32_t count = toInt(*in[1], loc);
    if(count < 0)
        fail("negative fill count", loc);
    out[0] = Value{int32Value(
        static_cast<std::uint64_t>(static_cast<std::uint32_t>(count))
            * static_cast<std::uint32_t>(data.unitBits),
        loc)};
}

void GraphEvaluator::tryEvaluate(const CAlignSize& data,
                                 std::span<const Value* const> in,
                                 std::span<std::optional<Value>> out,
                                 const yy::location& loc)
{
    if(!in[1])
        return;
    if(data.boundaryBits <= 0)
        fail("invalid alignment", loc);

    std::uint64_t position = static_cast<std::uint32_t>(toInt(*in[1], loc));
    std::uint64_t boundary = static_cast<std::uint32_t>(data.boundaryBits);
    std::uint64_t pad = (boundary - position % boundary) % boundary;
    out[0] = Value{int32Value(pad, loc)};
}

void GraphEvaluator::tryEvaluate(const CStringSize& data,
                                 std::span<const Value* const> in,
                                 std::span<std::optional<Value>> out,
                                 const yy::location& loc)
{
    if(!in[1])
        return;

    PreparedString prepared =
        normalizeString(data.type, toString(*in[1], loc), -1, loc);
    std::uint64_t bits = static_cast<std::uint64_t>(prepared.text.size()) * 8
                         + stringPrefixBits(data.type);
    out[0] = Value{int32Value(bits, loc)};
}

void GraphEvaluator::tryEvaluate(const CPrefixedStringSize& data,
                                 std::span<const Value* const> in,
                                 std::span<std::optional<Value>> out,
                                 const yy::location& loc)
{
    // operands: [out, start]
    if(!in[1])
        return;

    unsigned prefixBits = stringPrefixBits(data.type);
    std::int32_t start = toInt(*in[1], loc);
    std::uint32_t prefix =
        static_cast<std::uint32_t>(bits.readBits(start, prefixBits, loc));
    std::uint64_t totalBits =
        (static_cast<std::uint64_t>(prefix) + prefixBits / 8) * 8;
    if(totalBits > inst.maxBits)
        fail("string length exceeds the resource size limit", loc);
    out[0] = Value{int32Value(totalBits, loc)};
}

void GraphEvaluator::tryEvaluate(const CScannedStringSize& data,
                                 std::span<const Value* const> in,
                                 std::span<std::optional<Value>> out,
                                 const yy::location& loc)
{
    // operands: [out, start]
    if(!in[1])
        return;

    std::int32_t start = toInt(*in[1], loc);
    if(start < 0 || start % 8 != 0)
        fail("string field is not byte-aligned", loc);
    if(data.limitBits < start)
        fail("cstring starts past the end of the resource", loc);

    // The value is the bytes up to and including the first NUL. Anything after
    // it belongs to a later field, so the structural equations reject a size
    // that does not leave the rest of the layout intact.
    for(std::int32_t pos = start; pos < data.limitBits; pos += 8)
    {
        if(bits.readBits(pos, 8, loc) == 0)
        {
            out[0] = Value{int32Value(pos + 8 - start, loc)};
            return;
        }
    }
    fail("cstring has no terminator", loc);
}

void GraphEvaluator::tryEvaluate(const CDeclaredStringSize& data,
                                 std::span<const Value* const> in,
                                 std::span<std::optional<Value>> out,
                                 const yy::location& loc)
{
    if(!in[1])
        return;
    out[0] = Value{
        declaredStringBits(data.type, toInt(*in[1], loc), inst.maxBits, loc)};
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

PreparedString GraphEvaluator::normalizeString(SimpleType type,
                                               std::string str, int declared,
                                               yy::location loc) const
{
    PreparedString result;
    std::size_t original = str.size();

    // pstring and wstring have an implicit content cap; the others do not.
    std::size_t cap = std::numeric_limits<std::size_t>::max();
    if(type == SimpleType::PString)
        cap = 255;
    else if(type == SimpleType::WString)
        cap = 65535;

    bool hasWidth = declared >= 0;
    std::size_t area =
        hasWidth ? std::min<std::size_t>(static_cast<std::size_t>(declared), cap)
                 : 0;

    if(type == SimpleType::CString)
    {
        if(hasWidth)
        {
            std::size_t kept = std::min<std::size_t>(original, area);
            result.truncated = static_cast<std::int32_t>(original - kept);
            result.length = static_cast<std::int32_t>(kept);
            result.text = str.substr(0, kept);
            if(original < area)
            {
                // There is room for the terminator and for NUL padding.
                result.text.push_back('\0');
                result.text.append(area - kept - 1, '\0');
            }
            else
                result.missingTerminator = (original == area);
        }
        else
        {
            result.length = static_cast<std::int32_t>(original);
            result.text = std::move(str);
            if(result.text.empty() || result.text.back() != '\0')
                result.text.push_back('\0');
        }
    }
    else
    {
        std::size_t kept =
            std::min<std::size_t>(original, hasWidth ? area : cap);
        result.truncated = static_cast<std::int32_t>(original - kept);
        result.length = static_cast<std::int32_t>(kept);
        result.text = str.substr(0, kept);
        if(hasWidth)
            result.text.append(area - kept, '\0');
    }

    // The bytes they occupy must fit the configured resource limit.
    std::uint64_t bits =
        (static_cast<std::uint64_t>(result.text.size())
         + stringPrefixBits(type) / 8)
        * 8;
    if(bits > inst.maxBits)
        fail("string length exceeds the resource size limit", std::move(loc));

    return result;
}

PreparedString GraphEvaluator::prepareString(NodeId nodeId)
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
