#include "Core/LayoutBuilder.h"

#include "Core/GraphBuild.h"
#include "Core/GraphEval.h"
#include "Core/Journal.h"

#include <algorithm>
#include <utility>

namespace
{

[[noreturn]] void fail(std::string message, yy::location loc)
{
    throw EvalError(std::move(message), std::move(loc));
}

std::optional<std::int32_t> constantWidth(const Program& program,
                                          const SimpleField& field,
                                          const Scope& scope)
{
    if(!field.width.valid())
        return std::nullopt;
    try
    {
        Value value = evalConstExpr(program, field.width, scope);
        if(!isInt(value))
            return std::nullopt;
        return asInt(value);
    }
    catch(const EvalError&)
    {
        return std::nullopt;
    }
}

} // namespace

LayoutBuilder::LayoutBuilder(ResourceInstance& inst, Journal& journal,
                             std::optional<std::uint64_t> resourceBits,
                             bool assumeByteAlignedEnd)
    : inst(inst), journal(journal), resourceBits(resourceBits),
      assumeByteAlignedEnd(assumeByteAlignedEnd)
{}

NodeId LayoutBuilder::build(const TypeDefinition& type)
{
    yy::location loc = rootLocation(type);

    // RootStart is 0.
    SymId start = constantInt(0, loc);

    // RootEnd anchors the other side in DeRez: the root's end is the resource
    // size. In Rez the terminal boundary is a free symbol defined by the
    // content and the implicit padding.
    SymId end = bareSym(loc);
    if(resourceBits)
        inst.rootEnd = end =
            constantInt(static_cast<std::int32_t>(*resourceBits), loc);

    std::vector<NodeId> children;
    if(assumeByteAlignedEnd)
    {
        // The caller asserts that the declared fields fill the resource
        // exactly, so no implicit trailing `align byte` is added and the
        // fields end at the root end. This sidesteps right-anchoring through
        // CAlignSize, which is not invertible.
        children = instantiateFieldList(type.fields, false, start, end, loc);
    }
    else
    {
        // Resources are byte-granular, so every schema ends with an implicit
        // `align byte`. The declared fields end at their own boundary and the
        // padding covers the rest of the root's extent. An empty field list has
        // no boundary of its own: the padding starts where the root does.
        SymId contentEnd = type.fields.count ? boundarySym(loc) : start;
        children = instantiateFieldList(type.fields, false, start, contentEnd,
                                        loc);

        Node padding{AlignData{FillUnit::Byte}};
        padding.loc = loc;
        padding.size =
            addEquationSym(journal, CAlignSize{8}, {contentEnd}, loc);
        inst.rootPadding = addFieldNode(std::move(padding), contentEnd, end);
        children.push_back(inst.rootPadding);
    }

    NodeId root = makeSequence(children, start, end, loc);
    inst.root = root;
    inst.rootSize = inst.nodes[root].size;

    lowerExpressions(inst, journal, pending);
    pending.clear();
    return root;
}

NodeId LayoutBuilder::instantiateSwitchCase(const SwitchField& field,
                                            std::uint32_t caseIndex,
                                            SymId start, SymId end)
{
    if(caseIndex >= field.cases.size())
        fail("switch case index out of range", field.loc);

    const SwitchCase& c = field.cases[caseIndex];

    // The case body is ordinary instantiation, so its expressions lower here,
    // not in build(). Restore the pending list on every exit: a failed move is
    // rolled back, and stale targets would point at truncated symbol slots.
    std::size_t saved = pending.size();
    NodeId id = noNode;
    try
    {
        id = instantiateFields(c.fields, false, start, end, c.loc);
        lowerExpressions(inst, journal, pending);
    }
    catch(...)
    {
        pending.resize(saved);
        throw;
    }
    pending.resize(saved);

    Node node = inst.nodes[id];
    if(auto *seq = std::get_if<SequenceData>(&node.payload))
    {
        seq->caseIndex = caseIndex;
        journal.setNode(id, std::move(node));
    }
    return id;
}

NodeId LayoutBuilder::instantiateArrayElement(FieldId arrayField,
                                              std::uint32_t index, SymId start)
{
    const ArrayField& f = std::get<ArrayField>(inst.field(arrayField));
    SymId end = boundarySym(f.loc);

    // The element's subscript is its one-based position, so labels and
    // $$ArrayIndex see a concrete index, exactly as in the Rez path.
    std::vector<std::int32_t> savedPath = path;
    std::map<std::string, std::int32_t> savedIndices = indices;
    if(!f.name.empty())
        indices[f.name] = static_cast<std::int32_t>(index);
    path.push_back(static_cast<std::int32_t>(index));

    // The element's expressions lower here, like a switch case's: a failed
    // move is rolled back and stale targets would point at truncated slots.
    std::size_t savedPending = pending.size();
    NodeId id = noNode;
    try
    {
        id = instantiateFields(f.fields, true, start, end, f.loc);
        lowerExpressions(inst, journal, pending);
    }
    catch(...)
    {
        pending.resize(savedPending);
        path = std::move(savedPath);
        indices = std::move(savedIndices);
        throw;
    }
    pending.resize(savedPending);
    path = std::move(savedPath);
    indices = std::move(savedIndices);
    return id;
}

// ---------------------------------------------------------------------------
// Data hooks: schema-only defaults
// ---------------------------------------------------------------------------

yy::location LayoutBuilder::rootLocation(const TypeDefinition& type)
{
    return type.fields.count ? fieldLoc(inst.fieldAt(type.fields, 0))
                             : yy::location();
}

ExprId LayoutBuilder::takeValue(const SimpleField& field, ScopeId, bool)
{
    return field.value;
}

std::vector<ExprId> LayoutBuilder::takeCompound(const SimpleField&, ScopeId,
                                                bool)
{
    return {};
}

NodeId LayoutBuilder::instantiateArray(FieldId fieldId, const ArrayField& field,
                                       bool, SymId start, SymId end)
{
    // The array node owns the extent and the count; the tail hole owns the part
    // that is not realized yet, which is all of it until a move decides one.
    SymId count = makeArrayCount(fieldId, field);
    NodeId hole = instantiateArrayHole(start, end, field.loc);
    return makeContainer(ArrayData{fieldId, count}, {hole}, start, end,
                         field.loc);
}

NodeId LayoutBuilder::instantiateSwitch(FieldId fieldId,
                                        const SwitchField& field, bool,
                                        SymId start, SymId end)
{
    Node node{SwitchHoleData{fieldId}};
    node.loc = field.loc;
    node.size = bareSym(field.loc);
    return addFieldNode(std::move(node), start, end);
}

void LayoutBuilder::checkListEnd(bool, yy::location)
{}

// ---------------------------------------------------------------------------
// Shared machinery
// ---------------------------------------------------------------------------

std::vector<NodeId>
LayoutBuilder::instantiateFieldList(IdList<FieldTag> fields, bool inElement,
                                    SymId start, SymId end, yy::location loc)
{
    // One boundary symbol per gap. The first child starts at `start`, the last
    // child ends at `end`, and neighbouring children share the symbol between
    // them.
    std::vector<SymId> boundaries;
    boundaries.reserve(fields.count + 1);
    boundaries.push_back(start);
    for(std::uint32_t i = 1; i < fields.count; ++i)
        boundaries.push_back(boundarySym(loc));
    boundaries.push_back(end);

    std::vector<NodeId> children;
    children.reserve(fields.count);
    for(std::uint32_t i = 0; i < fields.count; ++i)
        children.push_back(instantiateField(inst.fieldAt(fields, i), inElement,
                                            boundaries[i], boundaries[i + 1]));

    checkListEnd(inElement, loc);
    return children;
}

NodeId LayoutBuilder::instantiateFields(IdList<FieldTag> fields,
                                        bool inElement, SymId start, SymId end,
                                        yy::location loc)
{
    return makeSequence(instantiateFieldList(fields, inElement, start, end, loc),
                        start, end, std::move(loc));
}

NodeId LayoutBuilder::instantiateField(FieldId fieldId, bool inElement,
                                       SymId start, SymId end)
{
    const Field& field = inst.field(fieldId);

    if(auto f = std::get_if<SimpleField>(&field))
        return instantiateSimpleField(fieldId, *f, inElement, start, end);

    if(auto f = std::get_if<ArrayField>(&field))
        return instantiateArray(fieldId, *f, inElement, start, end);

    if(auto f = std::get_if<SwitchField>(&field))
        return instantiateSwitch(fieldId, *f, inElement, start, end);

    if(auto f = std::get_if<LabelField>(&field))
    {
        Node node{LabelData{}};
        node.loc = f->loc;
        node.size = constantInt(0, f->loc);
        NodeId id = addFieldNode(std::move(node), start, end);
        journal.setLabel(std::make_pair(f->name, path), id);
        return id;
    }

    if(auto f = std::get_if<FillField>(&field))
        return instantiateFillField(fieldId, *f, start, end);

    fail("unsupported field", yy::location());
}

NodeId LayoutBuilder::instantiateSimpleField(FieldId fieldId,
                                             const SimpleField& f,
                                             bool inElement, SymId start,
                                             SymId end)
{
    ScopeId scope = makeScope(fieldId, f.loc);

    if(f.type == SimpleType::Point || f.type == SimpleType::Rect)
        return instantiateCompoundField(fieldId, f, scope, inElement, start, end);

    if(isStringType(f.type))
    {
        SymId value = pendingSym(takeValue(f, scope, inElement), scope, f.loc);

        SymId width = noSym;
        std::optional<std::int32_t> declaredValue;
        if(f.type == SimpleType::Char)
        {
            // A char is a one-byte string with no prefix.
            width = constantInt(1, f.loc);
            declaredValue = 1;
        }
        else if(f.width.valid())
        {
            width = pendingSym(f.width, scope, f.loc);
            declaredValue = constantWidth(*inst.program, f, inst.scopes[scope]);
        }

        // The declared width expression is used directly; CDeclaredStringSize
        // validates it and turns it into the field's size.
        SymId declared = width;

        Node node{StringFieldData{f.type, f.attrs, value, declared}};
        node.loc = f.loc;

        SymId size = noSym;
        if(declaredValue)
            size = constantInt(
                declaredStringBits(f.type, *declaredValue, inst.maxBits, f.loc),
                f.loc);
        else if(declared.valid())
        {
            // A declared width determines the size on its own; the content is
            // not an operand. This is the only sizing route in DeRez.
            size = addEquationSym(journal, CDeclaredStringSize{f.type},
                                  {declared}, f.loc);
        }
        else if(resourceBits
                && (f.type == SimpleType::PString
                    || f.type == SimpleType::WString))
        {
            // DeRez without a declared width: the prefix at the field's start
            // gives the size.
            size = addEquationSym(journal, CPrefixedStringSize{f.type}, {start},
                                  f.loc);
        }
        else if(resourceBits && f.type == SimpleType::CString)
        {
            // DeRez without a declared width: the field ends at its
            // terminator, which the scan finds before the resource end.
            size = addEquationSym(journal,
                                  CScannedStringSize{
                                      static_cast<std::int32_t>(*resourceBits)},
                                  {start}, f.loc);
        }
        else if(value.valid())
        {
            // Rez without a declared width: the content gives the size.
            size = addEquationSym(journal, CStringSize{f.type}, {value}, f.loc);
        }
        else
        {
            // Neither available. The size is left to the structural relation
            // between start, size, and end.
            size = bareSym(f.loc);
        }

        node.size = size;
        return addFieldNode(std::move(node), start, end);
    }

    SymId value = pendingSym(takeValue(f, scope, inElement), scope, f.loc);
    SymId width = noSym;
    if(f.type == SimpleType::BitString)
    {
        if(!f.width.valid())
            fail("bitstring without a length", f.loc);
        if(auto bits = constantWidth(*inst.program, f, inst.scopes[scope]))
        {
            if(*bits < 1 || *bits > 32)
                fail("Bitstring size out of range (" + std::to_string(*bits)
                         + ") should be 1<=n<=32",
                     f.loc);
        }
        width = pendingSym(f.width, scope, f.loc);
    }
    else if(auto bits = staticWidth(f.type))
        width = constantInt(static_cast<std::int32_t>(*bits), f.loc);
    else
        fail("unsupported simple field type", f.loc);

    Node node{IntFieldData{f.type, f.attrs, width, value}};
    node.loc = f.loc;
    node.size = width;
    NodeId id = addFieldNode(std::move(node), start, end);

    // DeRez: a field whose value comes from the type schema is also read from
    // the resource. `stored` is the pattern the bits hold; CFieldValue relates
    // it to the schema value and rejects a mismatch. The field's own value sym
    // stays the schema value, so the two directions meet in `stored`.
    if(resourceBits && f.value.valid() && value.valid())
    {
        SymId stored = bareSym(f.loc);
        addEquationTo(journal, stored, CPeek{},
                      {start, constantInt(0, f.loc), width}, f.loc);
        addEquationTo(journal, stored,
                      CFieldValue{(f.attrs & AttrUnsigned) != 0}, {value, width},
                      f.loc);
    }

    return id;
}

NodeId LayoutBuilder::instantiateCompoundField(FieldId fieldId,
                                               const SimpleField& f,
                                               ScopeId scope, bool inElement,
                                               SymId start, SymId end)
{
    std::vector<ExprId> components = takeCompound(f, scope, inElement);
    std::size_t expected = f.type == SimpleType::Rect ? 4 : 2;
    if(!components.empty() && components.size() != expected)
        fail(f.type == SimpleType::Rect ? "expected rect {t,l,b,r}"
                                        : "expected point {v,h}",
             f.loc);

    std::vector<SymId> boundaries;
    boundaries.reserve(expected + 1);
    boundaries.push_back(start);
    for(std::size_t i = 1; i < expected; ++i)
        boundaries.push_back(boundarySym(f.loc));
    boundaries.push_back(end);

    std::vector<NodeId> children;
    children.reserve(expected);
    for(std::size_t i = 0; i < expected; ++i)
    {
        SymId width = constantInt(16, f.loc);
        SymId value =
            components.empty() ? noSym
                               : pendingSym(components[i], scope, f.loc);
        Node node{IntFieldData{SimpleType::Integer, 0, width, value}};
        node.loc = f.loc;
        node.size = width;
        children.push_back(
            addFieldNode(std::move(node), boundaries[i], boundaries[i + 1]));
    }

    return makeSequence(children, start, end, f.loc);
}

NodeId LayoutBuilder::instantiateFillField(FieldId fieldId,
                                           const FillField& f, SymId start,
                                           SymId end)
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
    node.size = f.align
                    ? addEquationSym(journal, CAlignSize{unitBits}, {start},
                                     f.loc)
                    : addEquationSym(journal, CFillSize{unitBits}, {count},
                                     f.loc);
    return addFieldNode(std::move(node), start, end);
}

NodeId LayoutBuilder::instantiateArrayHole(SymId start, SymId end,
                                           yy::location loc)
{
    Node node{ArrayElementsHoleData{}};
    node.loc = loc;
    node.size = bareSym(loc);
    return addFieldNode(std::move(node), start, end);
}

NodeId LayoutBuilder::addFieldNode(Node node, SymId start, SymId end)
{
    node.start = start;
    node.end = end;
    SymId size = node.size;
    yy::location loc = node.loc;

    NodeId id = journal.addNode(std::move(node));

    // The field defines its end, which is the shared boundary with its next
    // sibling (or the enclosing sequence's end).
    relateNode(start, size, end, std::move(loc));
    return id;
}

NodeId LayoutBuilder::makeSequence(const std::vector<NodeId>& children,
                                   SymId start, SymId end, yy::location loc)
{
    return makeContainer(SequenceData{}, children, start, end, std::move(loc));
}

NodeId LayoutBuilder::makeContainer(NodePayload payload,
                                    const std::vector<NodeId>& children,
                                    SymId start, SymId end, yy::location loc)
{
    Node node{std::move(payload)};
    node.loc = loc;
    node.start = start;
    node.end = end;
    // An empty container has no extent: its size is the constant zero, so the
    // structural relation pins its two boundaries together.
    node.size = children.empty() ? constantInt(0, loc) : bareSym(loc);
    node.children = journal.addChildIds(children);

    NodeId id = journal.addNode(std::move(node));
    SymId size = inst.nodes[id].size;

    for(NodeId child : children)
    {
        Node updated = inst.nodes[child];
        updated.parent = id;
        journal.setNode(child, std::move(updated));
    }

    // A container's size follows from its boundaries like any other node's.
    relateNode(start, size, end, std::move(loc));
    return id;
}

void LayoutBuilder::relateNode(SymId start, SymId size, SymId end,
                               yy::location loc)
{
    addEquationTo(journal, end, CBinary{BinOp::Add}, {start, size}, loc);
    boundToResource(size, std::move(loc));
}

SymId LayoutBuilder::boundarySym(yy::location loc)
{
    SymId sym = bareSym(loc);
    boundToResource(sym, loc);
    return sym;
}

void LayoutBuilder::boundToResource(SymId sym, yy::location loc)
{
    // Rez lays out known, non-negative positions; only DeRez searches a space in
    // which a boundary or size can turn out to be impossible.
    if(!resourceBits)
        return;

    journal.addEquation(CRange{0, static_cast<std::int32_t>(*resourceBits)},
                        {sym}, std::move(loc));
}

SymId LayoutBuilder::bareSym(yy::location loc)
{
    Sym sym;
    sym.loc = std::move(loc);
    return journal.addSym(std::move(sym));
}

SymId LayoutBuilder::constantInt(std::int32_t value, yy::location loc)
{
    return addConstantSym(journal, Value{value}, std::move(loc));
}

SymId LayoutBuilder::pendingSym(ExprId expr, ScopeId scope, yy::location loc)
{
    if(!expr.valid())
        return noSym;

    // The placeholder is filled by the lowering pass before anything is
    // forced, so its value is never observed. It has no equation yet.
    SymId target = bareSym(std::move(loc));
    pending.push_back(PendingExpr{target, expr, scope});
    return target;
}

ScopeId LayoutBuilder::makeScope(FieldId field, yy::location loc)
{
    Scope scope;
    scope.field = field;
    scope.path = path;
    scope.indices = indices;
    return journal.addScope(std::move(scope));
}

SymId LayoutBuilder::makeArrayCount(FieldId fieldId, const ArrayField& field)
{
    SymId count = bareSym(field.loc);
    if(!field.name.empty())
        journal.setCount(std::make_pair(field.name, path), count);

    if(field.count.valid())
    {
        // `count == declared`. The declared expression lowers with the rest.
        ScopeId scope = makeScope(fieldId, field.loc);
        SymId declared = pendingSym(field.count, scope, field.loc);
        addEquationTo(journal, count, CBinary{BinOp::Add},
                      {declared, constantInt(0, field.loc)}, field.loc);
    }
    return count;
}

yy::location LayoutBuilder::fieldLoc(FieldId field) const
{
    return std::visit([](const auto& f) { return f.loc; }, inst.field(field));
}

void replaceChild(ResourceInstance& inst, Journal& journal, NodeId parent,
                  NodeId hole, std::span<const NodeId> replacements)
{
    Node parentNode = inst.nodes[parent];
    std::vector<NodeId> children;
    children.reserve(parentNode.children.count + replacements.size());
    for(std::uint32_t i = 0; i < parentNode.children.count; ++i)
        children.push_back(inst.child(parent, i));

    auto it = std::find(children.begin(), children.end(), hole);
    if(it == children.end())
        fail("hole is not a child of its parent", inst.nodes[hole].loc);
    it = children.erase(it);
    children.insert(it, replacements.begin(), replacements.end());

    parentNode.children = journal.addChildIds(children);
    journal.setNode(parent, std::move(parentNode));

    // The old hole is no longer part of the tree. Detaching it is how a stale
    // choice recognises that it no longer applies; rollback restores it.
    Node detached = inst.nodes[hole];
    detached.parent = noNode;
    journal.setNode(hole, std::move(detached));

    for(NodeId replacement : replacements)
    {
        Node replaced = inst.nodes[replacement];
        replaced.parent = parent;
        journal.setNode(replacement, std::move(replaced));
    }
}

void replaceChild(ResourceInstance& inst, Journal& journal, NodeId parent,
                  NodeId hole, NodeId replacement)
{
    replaceChild(inst, journal, parent, hole,
                 std::span<const NodeId>(&replacement, 1));
}
