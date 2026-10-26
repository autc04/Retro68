#include "Core/Compile.h"

#include "Core/Bits.h"
#include "Core/DataCompoundLayoutBuilder.h"
#include "Core/Expr.h"
#include "Core/GraphEval.h"
#include "Core/Journal.h"
#include "Core/Model.h"

#include <algorithm>
#include <cassert>
#include <cstdint>
#include <limits>
#include <map>
#include <sstream>
#include <string>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace
{

// ---------------------------------------------------------------------------
// Shared error/diagnostic state
// ---------------------------------------------------------------------------

struct Context
{
    explicit Context(DiagnosticSink sink) : sink(std::move(sink)) {}

    void error(std::string message, yy::location loc)
    {
        hadError = true;
        sink(Diagnostic(Diagnostic::error, std::move(message), std::move(loc)));
    }

    void warning(std::string message, yy::location loc)
    {
        sink(Diagnostic(Diagnostic::warning, std::move(message), std::move(loc)));
    }

    DiagnosticSink sink;
    bool hadError = false;
};

[[noreturn]] void fail(std::string message, yy::location loc)
{
    throw EvalError(std::move(message), std::move(loc));
}


const IntFieldData& intData(const Node& node)
{
    if(const auto *data = std::get_if<IntFieldData>(&node.payload))
        return *data;
    fail("expected an integer field node", node.loc);
}

const StringFieldData& stringData(const Node& node)
{
    if(const auto *data = std::get_if<StringFieldData>(&node.payload))
        return *data;
    fail("expected a string field node", node.loc);
}

// Report content dropped or a cstring terminator that could not be written,
// matching the diagnostics Apple's Rez emits for each type.
void warnAboutString(Context& ctx, SimpleType type, const PreparedString& str,
                     yy::location loc)
{
    if(type == SimpleType::CString)
    {
        if(str.truncated > 0)
            ctx.warning("C string too large, " + std::to_string(str.truncated)
                            + " characters truncated.",
                        std::move(loc));
        else if(str.missingTerminator)
            ctx.warning(
                "C string too large, the terminating '\\0' byte will be "
                "missing.",
                std::move(loc));
        return;
    }

    if(str.truncated <= 0)
        return;

    const char* message = "String too large, ";
    const char* unit = " bytes truncated.";
    if(type == SimpleType::PString)
    {
        message = "Pascal string too large, ";
        unit = " characters truncated.";
    }
    else if(type == SimpleType::WString)
    {
        message = "Word string too large, ";
        unit = " characters truncated.";
    }

    ctx.warning(std::string(message) + std::to_string(str.truncated) + unit,
                std::move(loc));
}

// ---------------------------------------------------------------------------
// RezBitSource: symbolic bit reader for CPeek
// ---------------------------------------------------------------------------

class RezBitSource : public BitSource
{
public:
    explicit RezBitSource(ResourceInstance& inst) : inst(inst) {}
    void setEvaluator(GraphEvaluator* eval) { this->eval = eval; }

    std::int32_t readBits(std::int64_t pos, std::int32_t nBits,
                          const yy::location& loc) override;

private:
    static std::uint64_t mask(unsigned n)
    {
        return n >= 64 ? ~std::uint64_t{0} : ((std::uint64_t{1} << n) - 1);
    }
    NodeId findContaining(NodeId node, std::size_t pos, yy::location loc);
    std::uint64_t readNodeBits(NodeId nodeId, std::size_t offset,
                               unsigned nBits, yy::location loc);

    ResourceInstance& inst;
    GraphEvaluator* eval = nullptr;
};

std::int32_t RezBitSource::readBits(std::int64_t pos, std::int32_t nBits,
                                    const yy::location& loc)
{
    if(nBits < 0 || nBits > 32)
        fail("invalid peek width", loc);
    if(pos < 0)
        fail("negative peek position", loc);

    std::uint64_t value = 0;
    std::size_t remaining = static_cast<std::size_t>(nBits);
    std::size_t p = static_cast<std::size_t>(pos);
    while(remaining > 0)
    {
        NodeId node = findContaining(inst.root, p, loc);
        std::size_t nodeStart = eval->startOf(node);
        std::size_t nodeSize = eval->sizeOf(node);
        std::size_t offset = p - nodeStart;

        if(nodeSize == 0)
        {
            // A label occupies no space; move to the next bit.
            ++p;
            continue;
        }

        std::size_t take = std::min(remaining, nodeSize - offset);
        if(take > 32)
            take = 32;
        std::uint64_t part = readNodeBits(node, offset, take, loc);
        value = (value << take) | (part & mask(take));
        p += take;
        remaining -= take;
    }

    // The value is raw; CPeek's evaluation applies the width's sign extension.
    return static_cast<std::int32_t>(value);
}

NodeId RezBitSource::findContaining(NodeId node, std::size_t pos,
                                    yy::location loc)
{
    const Node& n = inst.nodes[node];
    if(n.children.count == 0)
        return node;

    std::uint64_t start = eval->startOf(node);
    for(std::uint32_t i = 0; i < n.children.count; ++i)
    {
        NodeId child = inst.child(node, i);
        std::uint64_t cs = eval->startOf(child);
        if(pos < cs)
            break;
        std::uint64_t ce = cs + eval->sizeOf(child);
        if(pos < ce)
            return findContaining(child, pos, loc);
    }

    // A bit inside the node but not inside any child is padding. Return the
    // container; readNodeBits() treats it as zero.
    if(pos >= start && pos < start + eval->sizeOf(node))
        return node;

    fail("peek outside the resource", loc);
}

std::uint64_t RezBitSource::readNodeBits(NodeId nodeId, std::size_t offset,
                                         unsigned nBits, yy::location loc)
{
    const Node& node = inst.nodes[nodeId];
    switch(nodeKind(node))
    {
        case NodeKind::IntField:
        {
            const IntFieldData& data = intData(node);
            std::size_t width = static_cast<std::size_t>(eval->forceInt(data.width));
            if(offset + nBits > width)
                fail("peek crosses a field boundary", loc);
            std::uint64_t value = static_cast<std::uint64_t>(
                static_cast<std::int64_t>(eval->forceInt(data.value)));
            return (value >> (width - offset - nBits)) & mask(nBits);
        }

        case NodeKind::StringField:
        {
            const StringFieldData& data = stringData(node);
            PreparedString str = eval->prepareString(nodeId);
            unsigned prefix = GraphEvaluator::stringPrefixBits(data.type);
            if(offset < prefix)
            {
                std::uint64_t len = static_cast<std::uint64_t>(str.length);
                return (len >> (prefix - offset - nBits)) & mask(nBits);
            }
            std::size_t byteOffset = (offset - prefix) / 8;
            unsigned bitInByte = static_cast<unsigned>((offset - prefix) % 8);
            std::uint64_t value = 0;
            for(unsigned i = 0; i < nBits; ++i)
            {
                std::size_t bit = bitInByte + i;
                std::size_t byte = byteOffset + bit / 8;
                unsigned b = byte < str.text.size()
                                ? (static_cast<unsigned char>(str.text[byte])
                                   >> (7 - bit % 8))
                                      & 1u
                                : 0u;
                value = (value << 1) | b;
            }
            return value;
        }

        case NodeKind::Fill:
        case NodeKind::Align:
            return 0;

        case NodeKind::Label:
            return 0;

        case NodeKind::ArrayElementsHole:
        case NodeKind::SwitchHole:
            // The hole's size was readable, but its contents do not exist yet,
            // so there is no sym to depend on.
            throw UnknownValue("peek into an unresolved hole", std::move(loc));

        case NodeKind::Sequence:
        {
            std::size_t local = offset;
            for(std::uint32_t i = 0; i < node.children.count; ++i)
            {
                NodeId child = inst.child(nodeId, i);
                std::size_t childSize = eval->sizeOf(child);
                if(local + nBits <= childSize)
                    return readNodeBits(child, local, nBits, loc);
                if(local < childSize)
                {
                    // Spans several children; read bit by bit. This is rare
                    // and only used by forward peeks.
                    std::uint64_t value = 0;
                    std::size_t p = offset;
                    for(unsigned j = 0; j < nBits; ++j)
                    {
                        NodeId c = findContaining(nodeId, p, loc);
                        std::size_t off = p - eval->startOf(c);
                        std::uint64_t bit = readNodeBits(c, off, 1, loc);
                        value = (value << 1) | (bit & 1u);
                        ++p;
                    }
                    return value;
                }
                local -= childSize;
            }
            return 0;
        }
    }
    return 0;
}

// ---------------------------------------------------------------------------
// Materializer: Rez emission and diagnostics
// ---------------------------------------------------------------------------

class Materializer
{
public:
    Materializer(ResourceInstance& inst, Journal& journal, Context& ctx)
        : inst(inst), ctx(ctx), bitSource(inst),
          graph(inst, bitSource, journal)
    {
        bitSource.setEvaluator(&graph);
    }

    std::size_t forceRootSize();
    void settle(Journal& journal) { graph.apply(journal.takePendingEquations()); }
    bool fallBackUnresolvedStringWidths(Journal& journal);
    void checkArrayConstraints();
    std::string emit();
    std::string dump();
    bool hadError() const { return ctx.hadError; }

private:
    // --- emission ---

    void emitNode(NodeId id);
    void dumpNode(std::ostringstream& out, NodeId id, int depth);

    ResourceInstance& inst;
    Context& ctx;
    RezBitSource bitSource;
    GraphEvaluator graph;
    BitWriter writer;
};

std::size_t Materializer::forceRootSize()
{
    std::int32_t bits = graph.forceInt(inst.rootSize);
    if(bits < 0)
        fail("negative resource size", inst.nodes[inst.root].loc);
    if(static_cast<std::uint64_t>(bits) > inst.maxBits)
    {
        std::ostringstream msg;
        msg << "resource size " << bits << " bits exceeds the limit of "
            << inst.maxBits << " bits";
        fail(msg.str(), inst.nodes[inst.root].loc);
    }
    return static_cast<std::size_t>(bits);
}

// A declared string width that is still unknown after the graph settles can
// never resolve: Rez has no holes and adds no equations after instantiation, so
// the only way to be stuck is a dependency cycle. The content length is then
// the answer. Giving the size symbol the content equation breaks the cycle; the
// field also loses its declared width so emission does not normalize against a
// width that the fallback overrode.
bool Materializer::fallBackUnresolvedStringWidths(Journal& journal)
{
    std::vector<NodeId> unresolved;
    inst.nodes.forEach(
        [&](NodeId id, const Node& node)
        {
            const auto *data = std::get_if<StringFieldData>(&node.payload);
            if(!data || !data->declared.valid() || !data->value.valid())
                return;
            if(inst.syms[data->declared].state == SymState::Unknown)
                unresolved.push_back(id);
        });

    for(NodeId id : unresolved)
    {
        Node node = inst.nodes[id];
        const auto& data = std::get<StringFieldData>(node.payload);
        SimpleType type = data.type;
        SymId value = data.value;
        SymId size = node.size;
        yy::location loc = node.loc;

        StringFieldData fallback = data;
        fallback.declared = noSym;
        node.payload = fallback;
        journal.setNode(id, std::move(node));

        journal.addEquation(CStringSize{type}, {size, value}, loc);
    }
    return !unresolved.empty();
}

void Materializer::checkArrayConstraints()
{
    for(const auto& c : inst.arrayConstraints)
    {
        std::int32_t declared = graph.forceInt(c.declared);
        if(declared < 0 || static_cast<std::uint32_t>(declared) != c.actual)
        {
            std::ostringstream msg;
            msg << "array count is " << c.actual << " but the type says "
                << declared;
            ctx.error(msg.str(), c.loc);
        }
    }
}

std::string Materializer::emit()
{
    emitNode(inst.root);
    std::size_t expected = static_cast<std::size_t>(graph.forceInt(inst.rootSize));
    if(writer.sizeBits() != expected)
    {
        std::ostringstream msg;
        msg << "internal size mismatch: wrote " << writer.sizeBits()
            << " bits, expected " << expected;
        ctx.error(msg.str(), inst.nodes[inst.root].loc);
    }
    return writer.data();
}

std::string Materializer::dump()
{
    std::ostringstream out;
    dumpNode(out, inst.root, 0);
    return out.str();
}

void Materializer::emitNode(NodeId id)
{
    const Node& node = inst.nodes[id];
    switch(nodeKind(node))
    {
        case NodeKind::Sequence:
            for(std::uint32_t i = 0; i < node.children.count; ++i)
                emitNode(inst.child(id, i));
            break;

        case NodeKind::Label:
            break;

        case NodeKind::ArrayElementsHole:
        case NodeKind::SwitchHole:
            fail("unresolved hole in layout", node.loc);

        case NodeKind::Fill:
        case NodeKind::Align:
            writer.writeZeroBits(static_cast<std::size_t>(graph.sizeOf(id)));
            break;

        case NodeKind::IntField:
        {
            const IntFieldData& data = intData(node);
            std::int32_t width = graph.forceInt(data.width);
            if(width < 1 || width > 32)
                fail("invalid integer width", node.loc);
            std::int64_t value = graph.forceInt(data.value);
            std::int64_t minimum = -(std::int64_t{1} << (width - 1));
            std::int64_t maximum = (std::int64_t{1} << width) - 1;
            if(value < minimum || value > maximum)
            {
                std::ostringstream msg;
                msg << "The value " << value << " is too big to fit in "
                    << width << " bits";
                fail(msg.str(), node.loc);
            }
            writer.writeBits(static_cast<std::uint64_t>(value),
                             static_cast<unsigned>(width));
            break;
        }

        case NodeKind::StringField:
        {
            const StringFieldData& data = stringData(node);
            PreparedString str = graph.prepareString(id);
            warnAboutString(ctx, data.type, str, node.loc);
            if(data.type == SimpleType::PString)
                writer.writeBits(static_cast<std::uint64_t>(str.length), 8);
            else if(data.type == SimpleType::WString)
                writer.writeBits(static_cast<std::uint64_t>(str.length), 16);
            for(unsigned char c : str.text)
                writer.writeBits(c, 8);
            break;
        }
    }
}

void Materializer::dumpNode(std::ostringstream& out, NodeId id, int depth)
{
    const Node& n = inst.nodes[id];
    out << std::string(depth * 2, ' ');
    const char* kind = "?";
    switch(nodeKind(n))
    {
        case NodeKind::Sequence: kind = "sequence"; break;
        case NodeKind::IntField: kind = "int"; break;
        case NodeKind::StringField: kind = "string"; break;
        case NodeKind::Label: kind = "label"; break;
        case NodeKind::Fill: kind = "fill"; break;
        case NodeKind::Align: kind = "align"; break;
        case NodeKind::ArrayElementsHole: kind = "array-elements-hole"; break;
        case NodeKind::SwitchHole: kind = "switch-hole"; break;
    }
    out << kind << " #" << id.value;
    try
    {
        out << " start=" << graph.startOf(id) << " size=" << graph.sizeOf(id);
    }
    catch(const EvalError&)
    {
        out << " start=? size=?";
    }
    out << "\n";
    for(std::uint32_t i = 0; i < n.children.count; ++i)
        dumpNode(out, inst.child(id, i), depth + 1);
}

} // namespace

CompileResult compileResource(const Program& program,
                              const TypeDefinition& type,
                              DataId body,
                              const DiagnosticSink& sink,
                              std::size_t maxBytes)
{
    CompileResult result;
    Context ctx(sink);

    try
    {
        ResourceInstance inst;
        Journal journal(inst);
        inst.program = &program;
        inst.body = body;
        inst.maxBits = maxBytes > std::numeric_limits<std::size_t>::max() / 8
                           ? std::numeric_limits<std::size_t>::max()
                           : maxBytes * 8;

        DataCompoundLayoutBuilder builder(inst, journal, body);
        builder.build(type);

        Materializer materializer(inst, journal, ctx);
        materializer.settle(journal);
        // Fallbacks can unblock each other, so iterate until the graph is
        // quiescent and nothing else falls back.
        while(materializer.fallBackUnresolvedStringWidths(journal))
            materializer.settle(journal);
        materializer.checkArrayConstraints();
        materializer.forceRootSize();
        result.data = materializer.emit();
        result.layout = materializer.dump();
        result.ok = !ctx.hadError;
    }
    catch(const EvalError& e)
    {
        ctx.error(e.what(), e.location);
        result.ok = false;
    }
    catch(const std::exception& e)
    {
        ctx.error(e.what(), yy::location());
        result.ok = false;
    }

    return result;
}
