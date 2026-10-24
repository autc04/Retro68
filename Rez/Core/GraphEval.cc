#include "Core/GraphEval.h"

#include "Core/Expr.h"
#include "Core/Journal.h"

#include <algorithm>
#include <limits>
#include <sstream>
#include <type_traits>
#include <utility>
#include <variant>

// ---------------------------------------------------------------------------
// CycleError
// ---------------------------------------------------------------------------

struct CycleError : UnknownValue
{
    CycleError(std::string message, yy::location loc,
               std::vector<SymId> cycleSyms)
        : UnknownValue(std::move(message), std::move(loc)),
          cycle(std::move(cycleSyms))
    {}

    std::vector<SymId> cycle;
};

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

// ---------------------------------------------------------------------------
// GraphEvaluator
// ---------------------------------------------------------------------------

Value GraphEvaluator::force(SymId id)
{
    Sym& sym = inst.syms[id];
    switch(sym.state)
    {
        case SymState::Known:
            return sym.value;

        case SymState::Failed:
            throw EvalError("value could not be computed", sym.loc);

        case SymState::Evaluating:
        {
            auto it = std::find(stack.begin(), stack.end(), id);
            std::vector<SymId> cycle(it, stack.end());
            std::ostringstream msg;
            msg << "cyclic dependency";
            for(SymId s : cycle)
                msg << " -> sym#" << s.value;
            throw CycleError(msg.str(), sym.loc, std::move(cycle));
        }

        case SymState::Unknown:
        {
            journal.recordSym(id, sym);
            sym.state = SymState::Evaluating;
            stack.push_back(id);
            try
            {
                Value v = compute(id);
                stack.pop_back();
                sym.value = std::move(v);
                sym.state = SymState::Known;
                return sym.value;
            }
            catch(CycleError&)
            {
                stack.pop_back();
                sym.state = SymState::Unknown;
                throw;
            }
            catch(UnknownValue&)
            {
                stack.pop_back();
                sym.state = SymState::Unknown;
                throw;
            }
            catch(...)
            {
                stack.pop_back();
                sym.state = SymState::Failed;
                throw;
            }
        }
    }
    throw std::logic_error("unreachable");
}

std::int32_t GraphEvaluator::forceInt(SymId id)
{
    return toInt(force(id), inst.syms[id].loc);
}

Value GraphEvaluator::compute(SymId id)
{
    const Sym& sym = inst.syms[id];
    return std::visit(
        [&](const auto& c) -> Value
        {
            using T = std::decay_t<decltype(c)>;

            if constexpr(std::is_same_v<T, CConstant>)
                return c.value;

            else if constexpr(std::is_same_v<T, CBinary>)
                return applyBinary(c.op, force(c.a), force(c.b), sym.loc);

            else if constexpr(std::is_same_v<T, CUnary>)
                return applyUnary(c.op, force(c.a), sym.loc);

            else if constexpr(std::is_same_v<T, CStart>)
                return Value{static_cast<std::int32_t>(computeStart(c.node))};

            else if constexpr(std::is_same_v<T, CEnd>)
                return Value{static_cast<std::int32_t>(computeEnd(c.node))};

            else if constexpr(std::is_same_v<T, CStartFromEnd>)
                return Value{static_cast<std::int32_t>(
                    computeStartFromEnd(c.node))};

            else if constexpr(std::is_same_v<T, CPosition>)
                return Value{static_cast<std::int32_t>(
                    computePosition(c.node))};

            else if constexpr(std::is_same_v<T, CHoleSize>)
                unknown("hole size is not resolved", sym.loc);

            else if constexpr(std::is_same_v<T, CPeek>)
            {
                std::int32_t address = forceInt(c.address);
                std::int32_t offset = forceInt(c.offset);
                std::int32_t width = forceInt(c.width);
                return Value{bits.readBits(
                    static_cast<std::int64_t>(address) + offset,
                    width, sym.loc)};
            }

            else if constexpr(std::is_same_v<T, CSum>)
            {
                std::uint64_t total = 0;
                std::uint32_t n = inst.nodes[c.node].childCount;
                for(std::uint32_t i = 0; i < n; ++i)
                    total += static_cast<std::uint32_t>(
                        forceInt(inst.nodes[inst.child(c.node, i)].size));
                if(total > static_cast<std::uint64_t>(
                       std::numeric_limits<std::int32_t>::max()))
                    fail("layout size overflow", sym.loc);
                return Value{static_cast<std::int32_t>(total)};
            }

            else if constexpr(std::is_same_v<T, CFillSize>)
            {
                std::int32_t count = forceInt(c.count);
                if(count < 0)
                    fail("negative fill count", sym.loc);
                return Value{static_cast<std::int32_t>(
                    static_cast<std::uint64_t>(count) * c.unitBits)};
            }

            else if constexpr(std::is_same_v<T, CAlignSize>)
            {
                if(c.boundaryBits <= 0)
                    fail("invalid alignment", sym.loc);
                std::uint64_t pos = startOf(c.node);
                std::uint64_t pad = (c.boundaryBits - pos % c.boundaryBits)
                                    % c.boundaryBits;
                return Value{static_cast<std::int32_t>(pad)};
            }

            else if constexpr(std::is_same_v<T, CStringSize>)
            {
                return Value{static_cast<std::int32_t>(
                    static_cast<std::uint64_t>(prepareString(c.node).size()) * 8
                    + stringPrefixBits(stringData(inst.nodes[c.node]).type))};
            }

            else if constexpr(std::is_same_v<T, CDeclaredWidth>)
            {
                try
                {
                    std::int32_t width = forceInt(c.width);
                    if(width < 0)
                        fail("negative string length", sym.loc);
                    return Value{width};
                }
                catch(CycleError&)
                {
                    // A self-referential declared length (ppat idiom) has no
                    // unique solution. The supplied content is the sensible
                    // base, matching Apple Rez. The -1 is memoized, so the
                    // fallback is chosen once per field occurrence.
                    return Value{std::int32_t{-1}};
                }
            }

            else
            {
                static_assert(sizeof(T) == 0, "unhandled computation");
            }
        },
        sym.comp);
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

// start(node) = start(parent) + sum of sizes of preceding siblings.
std::uint64_t GraphEvaluator::computeStart(NodeId node)
{
    if(node == inst.root)
        return 0;

    const Node& n = inst.nodes[node];
    if(!n.parent.valid())
        return 0;

    std::uint64_t start = startOf(n.parent);
    for(std::uint32_t i = 0; i < inst.nodes[n.parent].childCount; ++i)
    {
        NodeId sibling = inst.child(n.parent, i);
        if(sibling == node)
            return start;
        start += sizeOf(sibling);
    }

    fail("node is not a child of its parent", n.loc);
}

// end(node) = end(parent) - sum of sizes of following siblings.
std::uint64_t GraphEvaluator::computeEnd(NodeId node)
{
    const Node& n = inst.nodes[node];
    if(node == inst.root)
    {
        if(!inst.rootEnd.valid())
            unknown("resource end is not anchored", n.loc);
        return static_cast<std::uint32_t>(forceInt(inst.rootEnd));
    }

    if(!n.parent.valid())
        unknown("node has no parent", n.loc);

    const Node& parent = inst.nodes[n.parent];
    std::uint64_t suffix = 0;
    bool found = false;
    for(std::uint32_t i = parent.childCount; i > 0; --i)
    {
        NodeId sibling = inst.child(n.parent, i - 1);
        if(sibling == node)
        {
            found = true;
            break;
        }
        suffix += sizeOf(sibling);
    }
    if(!found)
        fail("node is not a child of its parent", n.loc);

    std::uint64_t end = endOf(n.parent);
    if(suffix > end)
        fail("layout position underflow", n.loc);
    return end - suffix;
}

// start(node) = end(node) - size(node), for back-anchored fixed-size nodes.
std::uint64_t GraphEvaluator::computeStartFromEnd(NodeId node)
{
    std::uint64_t end = endOf(node);
    std::uint64_t size = sizeOf(node);
    if(size > end)
        fail("negative start position", inst.nodes[node].loc);
    return end - size;
}

// A zero-size marker has one position; either derivation is valid.
std::uint64_t GraphEvaluator::computePosition(NodeId node)
{
    const Node& n = inst.nodes[node];
    if(n.start.valid())
    {
        try
        {
            return startOf(node);
        }
        catch(CycleError&)
        {
            throw;
        }
        catch(UnknownValue&)
        {
            if(!n.end.valid())
                throw;
        }
    }
    else if(!n.end.valid())
        unknown("node has no position", n.loc);

    return endOf(node);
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

std::string GraphEvaluator::prepareString(NodeId nodeId)
{
    const Node& node = inst.nodes[nodeId];
    const StringFieldData& data = stringData(node);
    if(!data.value.valid())
        unknown("string value is not available", node.loc);
    std::string str = toString(force(data.value), node.loc);

    int declared = -1;
    if(data.declared.valid())
    {
        declared = forceInt(data.declared);
        if(declared < 0)
            declared = -1;
    }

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
            fail("string length exceeds the resource size limit", node.loc);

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
