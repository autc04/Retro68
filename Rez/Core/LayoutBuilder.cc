#include "Core/LayoutBuilder.h"

#include "Core/GraphBuild.h"
#include "Core/Journal.h"

#include <algorithm>
#include <limits>
#include <utility>

namespace
{

[[noreturn]] void fail(std::string message, yy::location loc)
{
    throw EvalError(std::move(message), std::move(loc));
}

// Size in bits of a string field whose declared width is known at
// instantiation. Mirrors GraphEvaluator::normalizeString: pstring and wstring
// cap their content, and the prefix is part of the field.
std::int32_t stringBits(SimpleType type, std::int32_t declared,
                        std::uint64_t maxBits, yy::location loc)
{
    if(declared < 0)
        fail("negative string length", loc);

    std::uint64_t effective = static_cast<std::uint32_t>(declared);
    std::uint64_t prefixBytes = 0;
    switch(type)
    {
        case SimpleType::PString:
            effective = std::min<std::uint64_t>(effective, 255);
            prefixBytes = 1;
            break;
        case SimpleType::WString:
            effective = std::min<std::uint64_t>(effective, 65535);
            prefixBytes = 2;
            break;
        default:
            break;
    }

    std::uint64_t bits = (effective + prefixBytes) * 8;
    if(bits > maxBits)
        fail("string length exceeds the resource size limit", loc);
    if(bits > static_cast<std::uint64_t>(
                  std::numeric_limits<std::int32_t>::max()))
        fail("string length out of range", loc);
    return static_cast<std::int32_t>(bits);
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
                             std::optional<std::uint64_t> resourceBits)
    : inst(inst), journal(journal), resourceBits(resourceBits)
{}

NodeId LayoutBuilder::build(const TypeDefinition& type)
{
    NodeId root = instantiateFields(type.fields, false, rootLocation(type));
    inst.root = root;
    inst.rootSize = inst.nodes[root].size;

    if(resourceBits)
        inst.rootEnd = constantInt(
            static_cast<std::int32_t>(*resourceBits), yy::location());

    buildStructuralEquations(inst, journal);
    lowerExpressions(inst, journal, pending);
    return root;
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
                                       bool)
{
    return instantiateHole(fieldId, true, field.loc);
}

NodeId LayoutBuilder::instantiateSwitch(FieldId fieldId,
                                        const SwitchField& field, bool)
{
    return instantiateHole(fieldId, false, field.loc);
}

void LayoutBuilder::checkListEnd(bool, yy::location)
{}

// ---------------------------------------------------------------------------
// Shared machinery
// ---------------------------------------------------------------------------

NodeId LayoutBuilder::instantiateFields(IdList<FieldTag> fields,
                                        bool inElement, yy::location loc)
{
    std::vector<NodeId> children;
    children.reserve(fields.count);
    for(std::uint32_t i = 0; i < fields.count; ++i)
        children.push_back(instantiateField(inst.fieldAt(fields, i), inElement));

    checkListEnd(inElement, loc);
    return makeSequence(children, std::move(loc));
}

NodeId LayoutBuilder::instantiateField(FieldId fieldId, bool inElement)
{
    const Field& field = inst.field(fieldId);

    if(auto f = std::get_if<SimpleField>(&field))
        return instantiateSimpleField(fieldId, *f, inElement);

    if(auto f = std::get_if<ArrayField>(&field))
        return instantiateArray(fieldId, *f, inElement);

    if(auto f = std::get_if<SwitchField>(&field))
        return instantiateSwitch(fieldId, *f, inElement);

    if(auto f = std::get_if<LabelField>(&field))
    {
        Node node{LabelData{}};
        node.loc = f->loc;
        node.size = constantInt(0, f->loc);
        NodeId id = addNode(std::move(node));
        journal.setLabel(std::make_pair(f->name, path), id);
        return id;
    }

    if(auto f = std::get_if<FillField>(&field))
        return instantiateFillField(fieldId, *f);

    fail("unsupported field", yy::location());
}

NodeId LayoutBuilder::instantiateSimpleField(FieldId fieldId,
                                             const SimpleField& f,
                                             bool inElement)
{
    ScopeId scope = makeScope(fieldId, f.loc);

    if(f.type == SimpleType::Point || f.type == SimpleType::Rect)
        return instantiateCompoundField(fieldId, f, scope, inElement);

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

        // The declared length is its own symbol so that the self-referential
        // fallback is a memoized decision and is covered by rollback. A char
        // width is constant and cannot cycle, so it is used directly.
        SymId declared = noSym;
        if(width.valid())
            declared = f.type == SimpleType::Char
                           ? width
                           : addEquationSym(journal, CDeclaredWidth{}, {width},
                                            f.loc);

        Node node{StringFieldData{f.type, f.attrs, value, declared}};
        node.loc = f.loc;
        NodeId id = addNode(std::move(node));

        SymId size = noSym;
        if(declaredValue)
            size = constantInt(
                stringBits(f.type, *declaredValue, inst.maxBits, f.loc), f.loc);
        else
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

    SymId value = pendingSym(takeValue(f, scope, inElement), scope, f.loc);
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

    Node node{IntFieldData{f.type, f.attrs, width, value}};
    node.loc = f.loc;
    node.size = width;
    return addNode(std::move(node));
}

NodeId LayoutBuilder::instantiateCompoundField(FieldId fieldId,
                                               const SimpleField& f,
                                               ScopeId scope, bool inElement)
{
    std::vector<ExprId> components = takeCompound(f, scope, inElement);
    std::size_t expected = f.type == SimpleType::Rect ? 4 : 2;
    if(!components.empty() && components.size() != expected)
        fail(f.type == SimpleType::Rect ? "expected rect {t,l,b,r}"
                                        : "expected point {v,h}",
             f.loc);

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
        children.push_back(addNode(std::move(node)));
    }

    return makeSequence(children, f.loc);
}

NodeId LayoutBuilder::instantiateFillField(FieldId fieldId,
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
        f.align ? addEquationSym(journal, CAlignSize{unitBits},
                                 {updated.start}, f.loc)
                : addEquationSym(journal, CFillSize{unitBits}, {count}, f.loc);
    journal.setNode(id, std::move(updated));
    return id;
}

NodeId LayoutBuilder::instantiateHole(FieldId fieldId, bool isArray,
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

NodeId LayoutBuilder::addNode(Node node)
{
    NodeId id = journal.addNode(std::move(node));
    Node updated = inst.nodes[id];
    if(!updated.start.valid())
        updated.start = bareSym(updated.loc);
    journal.setNode(id, std::move(updated));
    return id;
}

NodeId LayoutBuilder::makeSequence(const std::vector<NodeId>& children,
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

yy::location LayoutBuilder::fieldLoc(FieldId field) const
{
    return std::visit([](const auto& f) { return f.loc; }, inst.field(field));
}
