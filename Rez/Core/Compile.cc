#include "Core/Compile.h"

#include "Core/Bits.h"
#include "Core/Eval.h"
#include "Core/Force.h"
#include "Core/Model.h"

#include <algorithm>
#include <cassert>
#include <cstdint>
#include <limits>
#include <map>
#include <optional>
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

    DiagnosticSink sink;
    bool hadError = false;
};

[[noreturn]] void fail(std::string message, yy::location loc)
{
    throw EvalError(std::move(message), std::move(loc));
}

NodePayload emptyNodePayload(NodeKind kind, yy::location loc)
{
    switch(kind)
    {
        case NodeKind::Sequence: return SequenceData{};
        case NodeKind::Compound: return CompoundData{};
        case NodeKind::Array: return ArrayData{};
        case NodeKind::Switch: return SwitchData{};
        case NodeKind::Label: return LabelData{};
        default:
            fail("unsupported empty node kind", std::move(loc));
    }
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

// Compiler: instantiation
// ---------------------------------------------------------------------------

struct Cursor
{
    const std::vector<DataToken>* tokens = nullptr;
    std::size_t pos = 0;

    bool atEnd() const { return !tokens || pos >= tokens->size(); }
    bool isComma() const { return !atEnd() && (*tokens)[pos].kind == DataTokenKind::Comma; }
    bool isSemicolon() const { return !atEnd() && (*tokens)[pos].kind == DataTokenKind::Semicolon; }

    void skipSeparators()
    {
        while(!atEnd() && ((*tokens)[pos].kind == DataTokenKind::Comma
                        || (*tokens)[pos].kind == DataTokenKind::Semicolon))
            ++pos;
    }

    const DataItem& takeItem(yy::location loc)
    {
        skipSeparators();
        if(atEnd())
            fail("not enough values specified", std::move(loc));
        return (*tokens)[pos++].item;
    }

    const DataItem& takeItemInElement(yy::location loc)
    {
        while(isComma())
            ++pos;
        if(atEnd() || isSemicolon())
            fail("not enough values specified", std::move(loc));
        return (*tokens)[pos++].item;
    }

    void consumeDelimiter()
    {
        if(!atEnd() && (isComma() || isSemicolon()))
            ++pos;
    }
};

class Compiler
{
public:
    Compiler(ResourceInstance& inst, Context& ctx)
        : inst(inst), ctx(ctx)
    {}

    // --- instantiation ---

    NodeId build(const TypeDefinition& type, DataId body);

private:
    SymId addSym(Computation comp, yy::location loc);
    SymId constantInt(std::int32_t v, yy::location loc);
    ScopeId makeScope(FieldId field, yy::location loc);
    SymId pendingSym(ExprId expr, ScopeId scope, yy::location loc);
    NodeId addNode(Node node);
    NodeId makeSequence(const std::vector<NodeId>& children, yy::location loc,
                        NodeKind kind = NodeKind::Sequence);
    NodeId instantiateFields(const FieldRange& fields, Cursor& cur,
                             bool elementMode, bool checkExtra, yy::location loc);
    NodeId instantiateField(FieldId fieldId, Cursor& cur, bool elementMode);
    NodeId instantiateSimpleField(FieldId fieldId, const SimpleField& f,
                                  Cursor& cur, bool elementMode);
    ExprId resolveNamedValue(ExprId expr, ScopeId scope, int depth);
    std::vector<ExprId> compoundComponents(DataId compound, yy::location loc);
    NodeId instantiateCompoundField(FieldId fieldId, const SimpleField& f,
                                    ScopeId scope, const DataItem* item);
    std::uint32_t countSlots(FieldRange fields) const;
    NodeId instantiateArray(FieldId fieldId, const ArrayField& f,
                            const DataItem& item);
    NodeId instantiateSwitch(FieldId, const SwitchField& f, const DataItem& item);

    ResourceInstance& inst;
    Context& ctx;
    std::vector<std::int32_t> path;
    std::map<std::string, std::int32_t> indices;
    std::vector<PendingExpr> pending;
};

NodeId Compiler::build(const TypeDefinition& type, DataId body)
{
    // Pass 1 (structure): create every node and register every label, count,
    // and scope. Expressions are recorded as pending.
    const std::vector<DataToken>& tokens = inst.data(body).tokens;
    Cursor cur{&tokens, 0};
    NodeId root = instantiateFields(type.fields, cur, false, true,
                                    tokens.empty() ? yy::location()
                                                   : tokens.front().item.loc);
    inst.root = root;

    // Pass 2 (lowering): every label and count now exists, so each recorded
    // expression can become a Computation chain with explicit dependencies.
    lowerExpressions(inst, pending);

    return root;
}

SymId Compiler::addSym(Computation comp, yy::location loc)
{
    Sym s;
    s.comp = std::move(comp);
    s.loc = std::move(loc);
    return inst.syms.add(std::move(s));
}

SymId Compiler::constantInt(std::int32_t v, yy::location loc)
{
    return addSym(CConstant{Value{v}}, std::move(loc));
}

ScopeId Compiler::makeScope(FieldId field, yy::location loc)
{
    Scope s;
    s.field = field;
    s.path = path;
    s.indices = indices;
    return inst.scopes.add(std::move(s));
}

SymId Compiler::pendingSym(ExprId expr, ScopeId scope, yy::location loc)
{
    if(!expr.valid())
        return noSym;

    // The placeholder is replaced by the lowering pass before anything is
    // forced, so its value is never observed.
    SymId target = addSym(CConstant{Value{0}}, std::move(loc));
    pending.push_back(PendingExpr{target, expr, scope});
    return target;
}

NodeId Compiler::addNode(Node node)
{
    NodeId id = inst.nodes.add(std::move(node));
    inst.nodes[id].start = addSym(CStart{id}, inst.nodes[id].loc);
    return id;
}

NodeId Compiler::makeSequence(const std::vector<NodeId>& children,
                              yy::location loc, NodeKind kind)
{
    Node node{emptyNodePayload(kind, loc)};
    node.loc = loc;
    node.childFirst = static_cast<std::uint32_t>(inst.childIds.size());
    node.childCount = static_cast<std::uint32_t>(children.size());
    for(NodeId child : children)
        inst.childIds.push_back(child);

    NodeId id = addNode(std::move(node));

    for(NodeId child : children)
        inst.nodes[child].parent = id;

    inst.nodes[id].size = addSym(CSum{id}, loc);
    return id;
}

NodeId Compiler::instantiateFields(const FieldRange& fields, Cursor& cur,
                                   bool elementMode, bool checkExtra,
                                   yy::location loc)
{
    std::vector<NodeId> children;
    children.reserve(fields.count);
    for(std::uint32_t i = 0; i < fields.count; ++i)
        children.push_back(instantiateField(inst.fieldAt(fields, i), cur, elementMode));

    if(checkExtra)
    {
        cur.skipSeparators();
        if(!cur.atEnd())
            fail("extra value specified", cur.tokens->at(cur.pos).item.loc);
    }

    return makeSequence(children, std::move(loc));
}

NodeId Compiler::instantiateField(FieldId fieldId, Cursor& cur, bool elementMode)
{
    const Field& field = inst.field(fieldId);

    if(auto f = std::get_if<SimpleField>(&field))
        return instantiateSimpleField(fieldId, *f, cur, elementMode);

    if(auto f = std::get_if<ArrayField>(&field))
    {
        const DataItem& item = elementMode ? cur.takeItemInElement(f->loc)
                                           : cur.takeItem(f->loc);
        return instantiateArray(fieldId, *f, item);
    }

    if(auto f = std::get_if<SwitchField>(&field))
    {
        const DataItem& item = elementMode ? cur.takeItemInElement(f->loc)
                                           : cur.takeItem(f->loc);
        return instantiateSwitch(fieldId, *f, item);
    }

    if(auto f = std::get_if<LabelField>(&field))
    {
        Node node{LabelData{}};
        node.loc = f->loc;
        NodeId id = addNode(std::move(node));
        inst.nodes[id].size = constantInt(0, f->loc);
        inst.labels[std::make_pair(f->name, path)] = id;
        return id;
    }

    if(auto f = std::get_if<FillField>(&field))
    {
        int unitBits = static_cast<int>(f->unit);
        ScopeId scope = makeScope(fieldId, f->loc);
        SymId count = f->count.valid() ? pendingSym(f->count, scope, f->loc)
                                       : constantInt(1, f->loc);

        NodePayload payload = f->align
                                  ? NodePayload{AlignData{f->unit}}
                                  : NodePayload{FillData{f->unit, count}};
        Node node{std::move(payload)};
        node.loc = f->loc;
        NodeId id = addNode(std::move(node));
        if(f->align)
            inst.nodes[id].size = addSym(CAlignSize{id, unitBits}, f->loc);
        else
            inst.nodes[id].size = addSym(CFillSize{unitBits, count}, f->loc);
        return id;
    }

    fail("unsupported field", yy::location());
}

NodeId Compiler::instantiateSimpleField(FieldId fieldId, const SimpleField& f,
                                        Cursor& cur, bool elementMode)
{
    ScopeId scope = makeScope(fieldId, f.loc);
    bool needsValue = !f.value.valid();

    const DataItem* item = nullptr;
    if(needsValue)
    {
        item = &(elementMode ? cur.takeItemInElement(f.loc)
                             : cur.takeItem(f.loc));
        if(item->kind != DataItemKind::Expr && item->kind != DataItemKind::Compound)
            fail("case value where a value was expected", item->loc);
    }

    switch(f.type)
    {
        case SimpleType::Rect:
        case SimpleType::Point:
            return instantiateCompoundField(fieldId, f, scope, item);

        case SimpleType::Char:
        case SimpleType::PString:
        case SimpleType::WString:
        case SimpleType::String:
        case SimpleType::CString:
        {
            ExprId valueExpr = f.value.valid() ? f.value : item->expr;
            if(item && item->kind != DataItemKind::Expr)
                fail("compound value where a string was expected", item->loc);

            SymId value = pendingSym(valueExpr, scope, f.loc);
            SymId width = noSym;
            if(f.type == SimpleType::Char)
                width = constantInt(1, f.loc);
            else if(f.width.valid())
                width = pendingSym(f.width, scope, f.loc);

            Node node{StringFieldData{f.type, f.attrs, width, value}};
            node.loc = f.loc;
            NodeId id = addNode(std::move(node));
            inst.nodes[id].size = addSym(CStringSize{id}, f.loc);
            return id;
        }

        default:
        {
            ExprId valueExpr = f.value.valid() ? f.value : item->expr;
            if(item && item->kind != DataItemKind::Expr)
                fail("compound value where an integer was expected", item->loc);

            SymId width = noSym;
            if(f.type == SimpleType::BitString)
            {
                if(!f.width.valid())
                    fail("bitstring without a length", f.loc);
                width = pendingSym(f.width, scope, f.loc);
            }
            else if(auto bits = staticWidth(f.type))
                width = constantInt(static_cast<std::int32_t>(*bits), f.loc);
            else
                fail("unsupported simple field type", f.loc);

            Node node{IntFieldData{f.type, f.attrs, width,
                                   pendingSym(valueExpr, scope, f.loc)}};
            node.loc = f.loc;
            node.size = width;
            return addNode(std::move(node));
        }
    }
}

ExprId Compiler::resolveNamedValue(ExprId expr, ScopeId scope, int depth)
{
    const Scope& s = inst.scopes[scope];
    const Field* field = s.field.valid() ? &inst.field(s.field) : nullptr;
    return ::resolveNamedValue(*inst.program, field, expr, depth);
}

std::vector<ExprId> Compiler::compoundComponents(DataId compound, yy::location loc)
{
    std::vector<ExprId> out;
    for(const DataToken& token : inst.data(compound).tokens)
    {
        if(token.kind != DataTokenKind::Item)
            continue;
        if(token.item.kind != DataItemKind::Expr)
            fail("nested compound where a value was expected", token.item.loc);
        out.push_back(token.item.expr);
    }
    if(out.empty())
        fail("empty compound value", std::move(loc));
    return out;
}

NodeId Compiler::instantiateCompoundField(FieldId fieldId, const SimpleField& f,
                                          ScopeId scope, const DataItem* item)
{
    std::vector<ExprId> components;
    if(item)
    {
        if(item->kind == DataItemKind::Compound)
            components = compoundComponents(item->compound, item->loc);
        else
        {
            ExprId resolved = resolveNamedValue(item->expr, scope, 0);
            const Expr& e = inst.expr(resolved);
            if(e.kind != ExprKind::Compound)
                fail("expected a compound value", item->loc);
            components = e.args;
        }
    }
    else
    {
        ExprId resolved = resolveNamedValue(f.value, scope, 0);
        const Expr& e = inst.expr(resolved);
        if(e.kind != ExprKind::Compound)
            fail("expected a compound value", f.loc);
        components = e.args;
    }

    std::size_t expected = f.type == SimpleType::Rect ? 4 : 2;
    if(components.size() != expected)
        fail(f.type == SimpleType::Rect ? "expected rect {t,l,b,r}"
                                        : "expected point {v,h}", f.loc);

    std::vector<NodeId> children;
    for(ExprId component : components)
    {
        SymId width = constantInt(16, f.loc);
        Node node{IntFieldData{SimpleType::Integer, 0, width,
                               pendingSym(component, scope, f.loc)}};
        node.loc = f.loc;
        node.size = width;
        children.push_back(addNode(std::move(node)));
    }

    return makeSequence(children, f.loc, NodeKind::Compound);
}

std::uint32_t Compiler::countSlots(FieldRange fields) const
{
    std::uint32_t n = 0;
    for(std::uint32_t i = 0; i < fields.count; ++i)
    {
        const Field& f = inst.field(inst.fieldAt(fields, i));
        if(auto s = std::get_if<SimpleField>(&f))
        {
            if(!s->value.valid())
                ++n;
        }
        else if(std::holds_alternative<ArrayField>(f)
             || std::holds_alternative<SwitchField>(f))
            ++n;
    }
    return n;
}

NodeId Compiler::instantiateArray(FieldId fieldId, const ArrayField& f,
                                  const DataItem& item)
{
    if(item.kind != DataItemKind::Compound)
        fail("expected { ... } for array " + f.name, item.loc);

    const std::vector<DataToken>& tokens = inst.data(item.compound).tokens;
    Cursor cur{&tokens, 0};

    std::vector<int32_t> savedPath = path;
    std::map<std::string, std::int32_t> savedIndices = indices;

    std::vector<NodeId> elements;
    std::uint32_t slots = countSlots(f.fields);

    if(slots == 0)
    {
        // All-constant elements: the separators alone determine the count.
        std::uint32_t commas = 0, semis = 0;
        for(const DataToken& t : tokens)
        {
            if(t.kind == DataTokenKind::Item)
                fail("extra value specified", t.item.loc);
            if(t.kind == DataTokenKind::Comma)
                ++commas;
            else if(t.kind == DataTokenKind::Semicolon)
                ++semis;
        }

        std::uint32_t count = semis > 0 ? semis : (commas > 0 ? commas + 1 : 0);
        for(std::uint32_t i = 0; i < count; ++i)
        {
            path = savedPath;
            indices = savedIndices;
            if(!f.name.empty())
                indices[f.name] = static_cast<std::int32_t>(i + 1);
            path.push_back(static_cast<std::int32_t>(i + 1));
            elements.push_back(instantiateFields(f.fields, cur, true, false, f.loc));
        }
    }
    else
    {
        std::uint32_t index = 0;
        while(!cur.atEnd())
        {
            if(cur.isComma() || cur.isSemicolon())
                fail("empty array element", f.loc);

            ++index;
            path = savedPath;
            indices = savedIndices;
            if(!f.name.empty())
                indices[f.name] = static_cast<std::int32_t>(index);
            path.push_back(static_cast<std::int32_t>(index));

            elements.push_back(instantiateFields(f.fields, cur, true, false, f.loc));

            if(!cur.atEnd() && (cur.isComma() || cur.isSemicolon()))
                cur.consumeDelimiter();
        }
    }

    path = savedPath;
    indices = savedIndices;

    if(!f.name.empty())
    {
        auto key = std::make_pair(f.name, savedPath);
        inst.counts[key] = static_cast<std::uint32_t>(elements.size());

        if(f.count.valid())
        {
            ScopeId scope = makeScope(fieldId, f.loc);
            SymId declared = pendingSym(f.count, scope, f.loc);
            inst.arrayConstraints.push_back(
                ResourceInstance::ArrayConstraint{
                    declared, static_cast<std::uint32_t>(elements.size()), f.loc});
        }
    }

    return makeSequence(elements, f.loc, NodeKind::Array);
}

NodeId Compiler::instantiateSwitch(FieldId, const SwitchField& f,
                                   const DataItem& item)
{
    if(item.kind != DataItemKind::Case)
        fail("expected a case value", item.loc);

    const SwitchCase* selected = nullptr;
    for(const SwitchCase& c : f.cases)
        if(c.name == item.tag)
        {
            selected = &c;
            break;
        }

    if(!selected)
        fail("unknown switch case " + item.tag, item.loc);

    Cursor body{&inst.data(item.caseBody).tokens, 0};
    NodeId caseNode = instantiateFields(selected->fields, body, false, true,
                                        selected->loc);

    Node node{SwitchData{}};
    node.loc = f.loc;
    NodeId id = addNode(std::move(node));

    inst.nodes[caseNode].parent = id;
    inst.nodes[id].childFirst = static_cast<std::uint32_t>(inst.childIds.size());
    inst.nodes[id].childCount = 1;
    inst.childIds.push_back(caseNode);
    inst.nodes[id].size = addSym(CSum{id}, f.loc);
    return id;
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
    return static_cast<std::int32_t>(value);
}

NodeId RezBitSource::findContaining(NodeId node, std::size_t pos,
                                    yy::location loc)
{
    const Node& n = inst.nodes[node];
    if(n.childCount == 0)
        return node;

    std::uint64_t start = eval->startOf(node);
    for(std::uint32_t i = 0; i < n.childCount; ++i)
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
            std::string str = eval->prepareString(nodeId);
            unsigned prefix = GraphEvaluator::stringPrefixBits(data.type);
            if(offset < prefix)
            {
                std::uint64_t len = str.size();
                return (len >> (prefix - offset - nBits)) & mask(nBits);
            }
            std::size_t byteOffset = (offset - prefix) / 8;
            unsigned bitInByte = static_cast<unsigned>((offset - prefix) % 8);
            std::uint64_t value = 0;
            for(unsigned i = 0; i < nBits; ++i)
            {
                std::size_t bit = bitInByte + i;
                std::size_t byte = byteOffset + bit / 8;
                unsigned b = byte < str.size()
                                ? (static_cast<unsigned char>(str[byte]) >> (7 - bit % 8)) & 1u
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

        case NodeKind::Switch:
            return readNodeBits(inst.child(nodeId, 0), offset, nBits, loc);

        case NodeKind::Sequence:
        case NodeKind::Compound:
        case NodeKind::Array:
        {
            std::size_t local = offset;
            for(std::uint32_t i = 0; i < node.childCount; ++i)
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
// Evaluator: Rez emission and diagnostics
// ---------------------------------------------------------------------------

class Evaluator : private EvalServices
{
public:
    Evaluator(ResourceInstance& inst, Context& ctx)
        : inst(inst), ctx(ctx), bitSource(inst), graph(inst, bitSource, *this)
    {
        bitSource.setEvaluator(&graph);
    }

    std::size_t forceRootSize();
    void checkArrayConstraints();
    std::string emit();
    std::string dump();
    bool hadError() const { return ctx.hadError; }

private:
    // --- EvalServices (temporary, for CEvalExpr) ---

    std::optional<std::int32_t> label(
        const std::string& name,
        const std::vector<std::int32_t>& path) override;
    std::optional<std::int32_t> count(
        const std::string& name,
        const std::vector<std::int32_t>& path) override;
    std::int32_t peek(std::int64_t position, std::int32_t width,
                      const yy::location& loc) override;

    // --- emission ---

    void emitNode(NodeId id);
    void dumpNode(std::ostringstream& out, NodeId id, int depth);

    ResourceInstance& inst;
    Context& ctx;
    RezBitSource bitSource;
    GraphEvaluator graph;
    BitWriter writer;
};

std::size_t Evaluator::forceRootSize()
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

void Evaluator::checkArrayConstraints()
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

std::string Evaluator::emit()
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

std::string Evaluator::dump()
{
    std::ostringstream out;
    dumpNode(out, inst.root, 0);
    return out.str();
}

std::optional<std::int32_t> Evaluator::label(
    const std::string& name, const std::vector<std::int32_t>& path)
{
    auto it = inst.labels.find(std::make_pair(name, path));
    if(it == inst.labels.end())
        return std::nullopt;
    return static_cast<std::int32_t>(graph.startOf(it->second));
}

std::optional<std::int32_t> Evaluator::count(
    const std::string& name, const std::vector<std::int32_t>& path)
{
    auto it = inst.counts.find(std::make_pair(name, path));
    if(it == inst.counts.end())
        return std::nullopt;
    return static_cast<std::int32_t>(it->second);
}

std::int32_t Evaluator::peek(std::int64_t position, std::int32_t width,
                             const yy::location& loc)
{
    return bitSource.readBits(position, width, loc);
}

void Evaluator::emitNode(NodeId id)
{
    const Node& node = inst.nodes[id];
    switch(nodeKind(node))
    {
        case NodeKind::Sequence:
        case NodeKind::Compound:
        case NodeKind::Array:
            for(std::uint32_t i = 0; i < node.childCount; ++i)
                emitNode(inst.child(id, i));
            break;

        case NodeKind::Switch:
            emitNode(inst.child(id, 0));
            break;

        case NodeKind::Label:
            break;

        case NodeKind::Fill:
        case NodeKind::Align:
            writer.writeZeroBits(static_cast<std::size_t>(graph.sizeOf(id)));
            break;

        case NodeKind::IntField:
        {
            const IntFieldData& data = intData(node);
            std::int32_t width = graph.forceInt(data.width);
            if(width < 0 || width > 64)
                fail("invalid integer width", node.loc);
            std::int64_t value = graph.forceInt(data.value);
            writer.writeBits(static_cast<std::uint64_t>(value),
                             static_cast<unsigned>(width));
            break;
        }

        case NodeKind::StringField:
        {
            const StringFieldData& data = stringData(node);
            std::string str = graph.prepareString(id);
            if(data.type == SimpleType::PString)
                writer.writeBits(str.size(), 8);
            else if(data.type == SimpleType::WString)
                writer.writeBits(str.size(), 16);
            for(unsigned char c : str)
                writer.writeBits(c, 8);
            break;
        }
    }
}

void Evaluator::dumpNode(std::ostringstream& out, NodeId id, int depth)
{
    const Node& n = inst.nodes[id];
    out << std::string(depth * 2, ' ');
    const char* kind = "?";
    switch(nodeKind(n))
    {
        case NodeKind::Sequence: kind = "sequence"; break;
        case NodeKind::IntField: kind = "int"; break;
        case NodeKind::Compound: kind = "compound"; break;
        case NodeKind::StringField: kind = "string"; break;
        case NodeKind::Array: kind = "array"; break;
        case NodeKind::Switch: kind = "switch"; break;
        case NodeKind::Label: kind = "label"; break;
        case NodeKind::Fill: kind = "fill"; break;
        case NodeKind::Align: kind = "align"; break;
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
    for(std::uint32_t i = 0; i < n.childCount; ++i)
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
        inst.program = &program;
        inst.body = body;
        inst.maxBits = maxBytes > std::numeric_limits<std::size_t>::max() / 8
                           ? std::numeric_limits<std::size_t>::max()
                           : maxBytes * 8;

        Compiler compiler(inst, ctx);
        NodeId root = compiler.build(type, body);
        inst.root = root;
        inst.rootSize = inst.nodes[root].size;

        Evaluator evaluator(inst, ctx);
        evaluator.checkArrayConstraints();
        evaluator.forceRootSize();
        result.data = evaluator.emit();
        result.layout = evaluator.dump();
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
