#include "Core/Decompile.h"

#include <cstdint>
#include <cstdio>
#include <exception>
#include <limits>
#include <map>
#include <optional>
#include <sstream>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "Core/Bits.h"
#include "Core/Compile.h"
#include "Core/Expr.h"
#include "Core/GraphBuild.h"
#include "Core/GraphEval.h"
#include "Core/Journal.h"
#include "Diagnostic.h"

namespace
{

// ---------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------

std::int32_t signExtend(std::uint64_t value, unsigned width)
{
    if(width == 0)
        return 0;
    if(width >= 32)
        return static_cast<std::int32_t>(value);

    std::uint32_t mask = (std::uint32_t{1} << width) - 1;
    std::uint32_t result = static_cast<std::uint32_t>(value) & mask;
    if(result & (std::uint32_t{1} << (width - 1)))
        result |= ~mask;
    return static_cast<std::int32_t>(result);
}

bool isStringType(SimpleType type)
{
    return type == SimpleType::Char || type == SimpleType::String
           || type == SimpleType::PString || type == SimpleType::WString
           || type == SimpleType::CString;
}

const IntFieldData& intData(const Node& node)
{
    if(const auto *data = std::get_if<IntFieldData>(&node.payload))
        return *data;
    throw EvalError("expected an integer field node", node.loc);
}

// ---------------------------------------------------------------------------
// LayoutInstantiator: schema -> layout tree
// ---------------------------------------------------------------------------

class LayoutInstantiator
{
public:
    LayoutInstantiator(Program& program, ResourceInstance& inst,
                       Journal& journal, std::uint64_t resourceBits)
        : program(program), inst(inst), journal(journal),
          resourceBits(resourceBits)
    {}

    NodeId build(const TypeDefinition& type);

private:
    SymId bareSym(yy::location loc);
    SymId constantInt(std::int32_t value, yy::location loc);
    ScopeId makeScope(FieldId field, yy::location loc);
    SymId pendingSym(ExprId expr, ScopeId scope, yy::location loc);
    NodeId addNode(Node node);
    NodeId makeSequence(const std::vector<NodeId>& children, yy::location loc);
    yy::location fieldLoc(FieldId field) const;
    NodeId instantiateFields(IdList<FieldTag> fields, yy::location loc);
    NodeId instantiateField(FieldId fieldId);
    NodeId instantiateSimpleField(FieldId fieldId, const SimpleField& f);
    NodeId instantiateCompoundField(FieldId fieldId, const SimpleField& f);
    NodeId instantiateFillField(FieldId fieldId, const FillField& f);
    NodeId instantiateHole(FieldId fieldId, bool isArray, yy::location loc);

    Program& program;
    ResourceInstance& inst;
    Journal& journal;
    std::uint64_t resourceBits;
    std::vector<std::int32_t> path;
    std::map<std::string, std::int32_t> indices;
    std::vector<PendingExpr> pending;
};

NodeId LayoutInstantiator::build(const TypeDefinition& type)
{
    yy::location loc = type.fields.count ? fieldLoc(program.fieldAt(type.fields, 0))
                                         : yy::location();
    NodeId root = instantiateFields(type.fields, loc);
    inst.root = root;
    inst.rootSize = inst.nodes[root].size;
    inst.rootEnd = constantInt(static_cast<std::int32_t>(resourceBits),
                               yy::location());
    buildStructuralEquations(inst, journal);
    lowerExpressions(inst, journal, pending);
    return root;
}

SymId LayoutInstantiator::bareSym(yy::location loc)
{
    Sym sym;
    sym.loc = std::move(loc);
    return journal.addSym(std::move(sym));
}

SymId LayoutInstantiator::constantInt(std::int32_t value, yy::location loc)
{
    return addConstantSym(journal, Value{value}, std::move(loc));
}

ScopeId LayoutInstantiator::makeScope(FieldId field, yy::location loc)
{
    Scope scope;
    scope.field = field;
    scope.path = path;
    scope.indices = indices;
    return journal.addScope(std::move(scope));
}

SymId LayoutInstantiator::pendingSym(ExprId expr, ScopeId scope,
                                     yy::location loc)
{
    if(!expr.valid())
        return noSym;

    SymId target = bareSym(std::move(loc));
    pending.push_back(PendingExpr{target, expr, scope});
    return target;
}

NodeId LayoutInstantiator::addNode(Node node)
{
    NodeId id = journal.addNode(std::move(node));
    Node updated = inst.nodes[id];
    if(!updated.start.valid())
        updated.start = bareSym(updated.loc);
    journal.setNode(id, std::move(updated));
    return id;
}

NodeId LayoutInstantiator::makeSequence(const std::vector<NodeId>& children,
                                        yy::location loc)
{
    Node node{SequenceData{}};
    node.loc = loc;
    // A sequence shares its first child's start; addNode only allocates one
    // for an empty sequence.
    if(!children.empty())
        node.start = inst.nodes[children.front()].start;
    node.children = journal.addChildIds(children);

    NodeId id = addNode(std::move(node));

    for(NodeId child : children)
    {
        Node updated = inst.nodes[child];
        updated.parent = id;
        journal.setNode(child, std::move(updated));
    }

    Node updated = inst.nodes[id];
    updated.size = bareSym(loc);
    journal.setNode(id, std::move(updated));
    return id;
}

yy::location LayoutInstantiator::fieldLoc(FieldId field) const
{
    return std::visit([](const auto& f) { return f.loc; }, program.field(field));
}

NodeId LayoutInstantiator::instantiateFields(IdList<FieldTag> fields,
                                             yy::location loc)
{
    std::vector<NodeId> children;
    children.reserve(fields.count);
    for(std::uint32_t i = 0; i < fields.count; ++i)
        children.push_back(instantiateField(program.fieldAt(fields, i)));
    return makeSequence(children, std::move(loc));
}

NodeId LayoutInstantiator::instantiateField(FieldId fieldId)
{
    const Field& field = program.field(fieldId);

    if(auto f = std::get_if<SimpleField>(&field))
        return instantiateSimpleField(fieldId, *f);
    if(auto f = std::get_if<ArrayField>(&field))
        return instantiateHole(fieldId, true, f->loc);
    if(auto f = std::get_if<SwitchField>(&field))
        return instantiateHole(fieldId, false, f->loc);
    if(auto f = std::get_if<LabelField>(&field))
    {
        Node node{LabelData{}};
        node.loc = f->loc;
        node.size = constantInt(0, f->loc);
        NodeId id = addNode(std::move(node));
        journal.setLabel(LabelKey{f->name, path}, id);
        return id;
    }
    if(auto f = std::get_if<FillField>(&field))
        return instantiateFillField(fieldId, *f);

    throw EvalError("unsupported field", yy::location());
}

NodeId LayoutInstantiator::instantiateSimpleField(FieldId fieldId,
                                                  const SimpleField& f)
{
    ScopeId scope = makeScope(fieldId, f.loc);

    if(f.type == SimpleType::Point || f.type == SimpleType::Rect)
        return instantiateCompoundField(fieldId, f);

    SymId value = f.value.valid() ? pendingSym(f.value, scope, f.loc) : noSym;

    if(f.type == SimpleType::Char)
    {
        Node node{NodePayload{StringFieldData{f.type, f.attrs, value, noSym}}};
        node.loc = f.loc;
        node.size = constantInt(8, f.loc);
        return addNode(std::move(node));
    }

    if(isStringType(f.type))
    {
        SymId widthSym = f.width.valid() ? pendingSym(f.width, scope, f.loc)
                                         : noSym;
        SymId declared = noSym;
        if(widthSym.valid())
            declared = f.type == SimpleType::Char
                           ? widthSym
                           : addEquationSym(journal, CDeclaredWidth{},
                                            {widthSym}, f.loc);

        Node node{NodePayload{StringFieldData{f.type, f.attrs, value, declared}}};
        node.loc = f.loc;
        NodeId id = addNode(std::move(node));

        SymId size = noSym;
        if(f.type == SimpleType::String && f.width.valid())
        {
            try
            {
                Value width = evalConstExpr(program, f.width, inst.scopes[scope]);
                if(isInt(width))
                {
                    std::int32_t bytes = asInt(width);
                    if(bytes < 0
                       || bytes > std::numeric_limits<std::int32_t>::max() / 8)
                        throw EvalError("string length out of range", f.loc);
                    size = constantInt(bytes * 8, f.loc);
                }
            }
            catch(const EvalError&)
            {
                // A non-constant width leaves the size symbolic; the data-tree
                // attempt then reports that the string is not readable.
            }
        }

        if(!size.valid())
        {
            // Without a value symbol the equation still exists, so it reports
            // that the string content is not available.
            std::vector<SymId> sizeOperands;
            if(value.valid())
            {
                sizeOperands.push_back(value);
                if(declared.valid())
                    sizeOperands.push_back(declared);
            }
            size = addEquationSym(journal, CStringSize{id},
                                  std::move(sizeOperands), f.loc);
        }

        Node updated = inst.nodes[id];
        updated.size = size;
        journal.setNode(id, std::move(updated));
        return id;
    }

    SymId width = noSym;
    if(f.type == SimpleType::BitString)
    {
        if(!f.width.valid())
            throw EvalError("bitstring without a length", f.loc);
        width = pendingSym(f.width, scope, f.loc);
    }
    else if(auto bits = staticWidth(f.type))
        width = constantInt(static_cast<std::int32_t>(*bits), f.loc);
    else
        throw EvalError("unsupported simple field type", f.loc);

    Node node{NodePayload{IntFieldData{f.type, f.attrs, width, value}}};
    node.loc = f.loc;
    node.size = width;
    return addNode(std::move(node));
}

NodeId LayoutInstantiator::instantiateCompoundField(FieldId,
                                                    const SimpleField& f)
{
    unsigned count = f.type == SimpleType::Rect ? 4 : 2;
    std::vector<NodeId> children;
    children.reserve(count);
    for(unsigned i = 0; i < count; ++i)
    {
        SymId width = constantInt(16, f.loc);
        Node node{NodePayload{
            IntFieldData{SimpleType::Integer, 0, width, noSym}}};
        node.loc = f.loc;
        node.size = width;
        children.push_back(addNode(std::move(node)));
    }
    return makeSequence(children, f.loc);
}

NodeId LayoutInstantiator::instantiateFillField(FieldId fieldId,
                                                const FillField& f)
{
    int unitBits = static_cast<int>(f.unit);
    ScopeId scope = makeScope(fieldId, f.loc);
    SymId count = f.count.valid() ? pendingSym(f.count, scope, f.loc)
                                  : constantInt(1, f.loc);

    NodePayload payload = f.align
                              ? NodePayload{AlignData{f.unit}}
                              : NodePayload{FillData{f.unit, count}};
    Node node{std::move(payload)};
    node.loc = f.loc;
    NodeId id = addNode(std::move(node));

    Node updated = inst.nodes[id];
    updated.size =
        f.align
            ? addEquationSym(journal, CAlignSize{unitBits}, {updated.start},
                             f.loc)
            : addEquationSym(journal, CFillSize{unitBits}, {count}, f.loc);
    journal.setNode(id, std::move(updated));
    return id;
}

NodeId LayoutInstantiator::instantiateHole(FieldId fieldId, bool isArray,
                                           yy::location loc)
{
    NodePayload payload = isArray
                              ? NodePayload{ArrayElementsHoleData{fieldId}}
                              : NodePayload{SwitchHoleData{fieldId}};
    Node node{std::move(payload)};
    node.loc = loc;
    node.size = bareSym(loc);
    return addNode(std::move(node));
}

// ---------------------------------------------------------------------------
// BlobBitSource: CPeek over the resource bytes
// ---------------------------------------------------------------------------

class BlobBitSource : public BitSource
{
public:
    explicit BlobBitSource(BitReader& reader) : reader(reader) {}

    std::int32_t readBits(std::int64_t position, std::int32_t width,
                          const yy::location& loc) override
    {
        std::uint64_t value = 0;
        if(position < 0 || width <= 0 || width > 64
           || !reader.peekBits(static_cast<std::size_t>(position),
                               static_cast<unsigned>(width), value))
            throw EvalError("peek outside the resource", loc);
        return static_cast<std::int32_t>(value);
    }

private:
    BitReader& reader;
};

// ---------------------------------------------------------------------------
// LayoutDecoder: layout + syms + blob -> data tree
// ---------------------------------------------------------------------------

class LayoutDecoder
{
public:
    LayoutDecoder(Program& program, ResourceInstance& inst,
                  GraphEvaluator& graph, std::string_view data,
                  BitReader& reader)
        : program(program), inst(inst), graph(graph), data_(data),
          reader_(reader)
    {}

    bool decode(const TypeDefinition& type, DataCompound& compound)
    {
        return decodeFields(type.fields, inst.root, compound);
    }

    const std::string& error() const { return error_; }

private:
    bool fail(std::string message, yy::location loc);
    std::uint64_t readBitsAt(std::uint64_t position, unsigned width,
                             yy::location loc);
    std::string matchNamedValue(const SimpleField& field, const Scope& scope,
                                std::uint64_t value, unsigned width) const;
    ExprId addInt(std::int32_t value, yy::location loc);
    ExprId addString(std::string value, yy::location loc);
    ExprId addIdentifier(std::string name, yy::location loc);
    void addValueItem(DataCompound& compound, ExprId expr, yy::location loc);
    void addCompoundItem(DataCompound& compound, DataId data,
                         yy::location loc);
    bool decodeFields(IdList<FieldTag> fields, NodeId parent,
                      DataCompound& compound);
    bool decodeSimple(const SimpleField& field, NodeId node,
                      const Scope& scope, DataCompound& compound);
    bool decodeCompound(const SimpleField& field, NodeId node,
                        DataCompound& compound);

    Program& program;
    ResourceInstance& inst;
    GraphEvaluator& graph;
    std::string_view data_;
    BitReader& reader_;
    std::string error_;
};

bool LayoutDecoder::fail(std::string message, yy::location loc)
{
    if(error_.empty())
    {
        std::ostringstream out;
        // Locations may outlive the lexer's filename string. Do not
        // dereference loc.begin.filename here.
        if(loc.begin.line > 0)
            out << loc.begin.line << ":" << loc.begin.column << ": ";
        out << message;
        error_ = out.str();
    }
    return false;
}

std::uint64_t LayoutDecoder::readBitsAt(std::uint64_t position,
                                        unsigned width, yy::location loc)
{
    std::uint64_t value = 0;
    if(width == 0 || width > 64
       || position + width > data_.size() * 8
       || !reader_.peekBits(static_cast<std::size_t>(position), width, value))
    {
        fail("resource is too short for a field", std::move(loc));
        return 0;
    }
    return value;
}

std::string LayoutDecoder::matchNamedValue(const SimpleField& field,
                                           const Scope& scope,
                                           std::uint64_t value,
                                           unsigned width) const
{
    if(width == 0)
        return {};

    std::uint32_t mask = width >= 32
                             ? std::uint32_t{0xFFFFFFFFu}
                             : ((std::uint32_t{1} << width) - 1);
    std::uint32_t bits = static_cast<std::uint32_t>(value) & mask;

    for(const auto& named : field.namedValues)
    {
        try
        {
            Value namedValue = evalConstExpr(program, named.second, scope);
            if(isInt(namedValue)
               && (static_cast<std::uint32_t>(asInt(namedValue)) & mask) == bits)
                return named.first;
        }
        catch(const EvalError&)
        {
            // A named value that is not a constant cannot match.
        }
    }
    return {};
}

ExprId LayoutDecoder::addInt(std::int32_t value, yy::location loc)
{
    Expr e;
    e.kind = ExprKind::IntLit;
    e.loc = std::move(loc);
    e.intValue = value;
    return program.exprs.add(std::move(e));
}

ExprId LayoutDecoder::addString(std::string value, yy::location loc)
{
    Expr e;
    e.kind = ExprKind::StringLit;
    e.loc = std::move(loc);
    e.text = std::move(value);
    return program.exprs.add(std::move(e));
}

ExprId LayoutDecoder::addIdentifier(std::string name, yy::location loc)
{
    Expr e;
    e.kind = ExprKind::Identifier;
    e.loc = std::move(loc);
    e.text = std::move(name);
    return program.exprs.add(std::move(e));
}

void LayoutDecoder::addValueItem(DataCompound& compound, ExprId expr,
                                 yy::location loc)
{
    DataItem item;
    item.kind = DataItemKind::Expr;
    item.expr = expr;
    item.loc = std::move(loc);

    DataToken token;
    token.kind = DataTokenKind::Item;
    token.item = std::move(item);
    compound.tokens.push_back(std::move(token));
}

void LayoutDecoder::addCompoundItem(DataCompound& compound, DataId data,
                                    yy::location loc)
{
    DataItem item;
    item.kind = DataItemKind::Compound;
    item.compound = data;
    item.loc = std::move(loc);

    DataToken token;
    token.kind = DataTokenKind::Item;
    token.item = std::move(item);
    compound.tokens.push_back(std::move(token));
}

bool LayoutDecoder::decodeFields(IdList<FieldTag> fields, NodeId parent,
                                 DataCompound& compound)
{
    if(inst.childCount(parent) != fields.count)
        return fail("layout does not match the schema",
                    inst.nodes[parent].loc);

    for(std::uint32_t i = 0; i < fields.count; ++i)
    {
        FieldId id = program.fieldAt(fields, i);
        const Field& field = program.field(id);
        NodeId node = inst.child(parent, i);

        if(auto simple = std::get_if<SimpleField>(&field))
        {
            Scope scope;
            scope.field = id;
            if(!decodeSimple(*simple, node, scope, compound))
                return false;
        }
        else if(std::holds_alternative<LabelField>(field)
                || std::holds_alternative<FillField>(field))
        {
            // Zero-size or filler content; it contributes to the layout but
            // not to the data tree.
        }
        else if(auto array = std::get_if<ArrayField>(&field))
        {
            return fail("array fields are not supported by the layout decoder",
                        array->loc);
        }
        else if(auto sw = std::get_if<SwitchField>(&field))
        {
            return fail("switch fields are not supported by the layout decoder",
                        sw->loc);
        }
    }
    return true;
}

bool LayoutDecoder::decodeSimple(const SimpleField& field, NodeId node,
                                 const Scope& scope, DataCompound& compound)
{
    if(field.type == SimpleType::Point || field.type == SimpleType::Rect)
        return decodeCompound(field, node, compound);

    if(field.value.valid())
        return true; // Constant field: it occupies bits but emits nothing.

    if(field.type == SimpleType::Char)
    {
        std::uint64_t value = readBitsAt(graph.startOf(node), 8, field.loc);
        std::string text(1, static_cast<char>(value & 0xFF));
        addValueItem(compound, addString(std::move(text), field.loc),
                     field.loc);
        return true;
    }

    if(isStringType(field.type))
    {
        // A supported fixed-width string has a known size; everything else
        // raises UnknownValue from CStringSize because the value is not
        // present in a DeRez layout.
        std::uint64_t bits = graph.sizeOf(node);
        if(bits % 8 != 0)
            return fail("string field is not byte-aligned", field.loc);

        std::uint64_t position = graph.startOf(node);
        std::string text;
        text.reserve(static_cast<std::size_t>(bits / 8));
        for(std::uint64_t i = 0; i < bits / 8; ++i)
            text.push_back(
                static_cast<char>(readBitsAt(position + i * 8, 8, field.loc)
                                  & 0xFF));
        addValueItem(compound, addString(std::move(text), field.loc),
                     field.loc);
        return true;
    }

    const IntFieldData& data = intData(inst.nodes[node]);
    std::int32_t signedWidth = graph.forceInt(data.width);
    if(signedWidth <= 0)
        return fail("invalid field width", field.loc);

    std::uint64_t value = readBitsAt(graph.startOf(node),
                                     static_cast<unsigned>(signedWidth),
                                     field.loc);

    std::int32_t decoded;
    if(field.type == SimpleType::Boolean)
        decoded = static_cast<std::int32_t>(value & 1);
    else if(field.type == SimpleType::BitString)
        decoded = static_cast<std::int32_t>(value);
    else
        decoded = signExtend(value, static_cast<unsigned>(signedWidth));

    std::string name = matchNamedValue(field, scope, value,
                                       static_cast<unsigned>(signedWidth));
    if(!name.empty())
        addValueItem(compound, addIdentifier(std::move(name), field.loc),
                     field.loc);
    else
        addValueItem(compound, addInt(decoded, field.loc), field.loc);
    return true;
}

bool LayoutDecoder::decodeCompound(const SimpleField& field, NodeId node,
                                   DataCompound& compound)
{
    unsigned count = field.type == SimpleType::Rect ? 4 : 2;
    if(field.value.valid())
        return true;

    std::uint64_t position = graph.startOf(node);
    DataCompound values;
    for(unsigned i = 0; i < count; ++i)
    {
        std::uint64_t value = readBitsAt(position + i * 16, 16, field.loc);
        addValueItem(values, addInt(signExtend(value, 16), field.loc),
                     field.loc);
    }

    DataId id = program.data.add(std::move(values));
    addCompoundItem(compound, id, field.loc);
    return true;
}

} // namespace

DecodeResult decodeResource(Program& program, const TypeDefinition& type,
                            std::string_view data, std::size_t maxBytes)
{
    DecodeResult result;

    if(data.size() > maxBytes)
    {
        result.error = "resource is larger than the configured limit";
        return result;
    }

    std::uint64_t resourceBits = static_cast<std::uint64_t>(data.size()) * 8;
    if(resourceBits
       > static_cast<std::uint64_t>(std::numeric_limits<std::int32_t>::max()))
    {
        result.error = "resource is too large for the layout model";
        return result;
    }

    ResourceInstance inst;
    inst.program = &program;
    inst.maxBits = maxBytes > std::numeric_limits<std::size_t>::max() / 8
                       ? std::numeric_limits<std::size_t>::max()
                       : maxBytes * 8;

    Journal journal(inst);

    DataCompound compound;
    try
    {
        LayoutInstantiator builder(program, inst, journal, resourceBits);
        builder.build(type);

        BitReader reader(data);
        BlobBitSource bits(reader);
        GraphEvaluator graph(inst, bits, journal);
        LayoutDecoder decoder(program, inst, graph, data, reader);

        if(!decoder.decode(type, compound))
        {
            result.error = decoder.error().empty() ? "decoder failed"
                                                   : decoder.error();
            return result;
        }

        std::uint64_t rootBits = graph.sizeOf(inst.root);
        if(rootBits > resourceBits)
        {
            result.error = "resource is too short for the layout";
            return result;
        }

        std::uint64_t extra = resourceBits - rootBits;
        if(extra >= 8)
        {
            result.error = "trailing bytes after decoding";
            return result;
        }

        // Resources are byte-granular, so a schema that is not a whole number
        // of bytes leaves zero padding in the final byte.
        if(extra > 0)
        {
            std::uint64_t padding = 0;
            if(!reader.peekBits(static_cast<std::size_t>(rootBits),
                                static_cast<unsigned>(extra), padding)
               || padding != 0)
            {
                result.error = "non-zero padding after decoding";
                return result;
            }
        }
    }
    catch(const EvalError& e)
    {
        result.error = e.what();
        return result;
    }
    catch(const std::exception& e)
    {
        result.error = e.what();
        return result;
    }

    DataId body = program.data.add(std::move(compound));

    std::ostringstream compileErrors;
    CompileResult compiled = compileResource(
        program, type, body,
        [&](const Diagnostic& diagnostic)
        {
            compileErrors << diagnostic << '\n';
        },
        maxBytes);

    if(!compiled.ok)
    {
        fprintf(stderr, "DEBUG: round-trip compile failed: %s\n",
                compileErrors.str().c_str());
        result.error = "round-trip compile failed";
        std::string details = compileErrors.str();
        if(!details.empty())
            result.error += ": " + details;
        return result;
    }

    if(compiled.data != std::string(data))
    {
        result.error = "round-trip verification failed";
        return result;
    }

    result.ok = true;
    result.body = body;
    return result;
}
