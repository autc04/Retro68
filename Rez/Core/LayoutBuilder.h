#ifndef REZ_CORE_LAYOUTBUILDER_H
#define REZ_CORE_LAYOUTBUILDER_H

#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "Core/Expr.h"
#include "Core/Model.h"

class Journal;

// Builds a layout tree from a schema. Without overrides it is schema-only: it
// creates every node and symbol but consumes no resource data, so arrays and
// switches become holes. DataCompoundLayoutBuilder overrides the data hooks to
// drive the same machinery from a parsed DataCompound.
class LayoutBuilder
{
public:
    LayoutBuilder(ResourceInstance& inst, Journal& journal,
                  std::optional<std::uint64_t> resourceBits = std::nullopt,
                  bool assumeByteAlignedEnd = false);
    virtual ~LayoutBuilder() = default;

    NodeId build(const TypeDefinition& type);

    // Instantiate one case body of a switch on the given boundaries. The
    // resulting sequence records the case index, which is how the decoder
    // names the branch it decoded.
    NodeId instantiateSwitchCase(const SwitchField& field,
                                 std::uint32_t caseIndex, SymId start,
                                 SymId end);

    // The un-realized tail of an ArrayData node, spanning the given extent.
    NodeId instantiateArrayHole(SymId start, SymId end, yy::location loc);

    // Realize one element of an array at its one-based `index`, starting at
    // `start`. The element's trailing boundary is fresh, so the caller can move
    // the tail onto it; the returned node's `start` and `end` are the element's
    // boundaries.
    NodeId instantiateArrayElement(FieldId arrayField, std::uint32_t index,
                                   SymId start);

protected:
    // --- data hooks; the defaults are the schema-only behaviour ---

    virtual yy::location rootLocation(const TypeDefinition& type);
    virtual ExprId takeValue(const SimpleField& field, ScopeId scope,
                             bool inElement);
    virtual std::vector<ExprId> takeCompound(const SimpleField& field,
                                             ScopeId scope, bool inElement);
    virtual NodeId instantiateArray(FieldId fieldId, const ArrayField& field,
                                    bool inElement, SymId start, SymId end);
    virtual NodeId instantiateSwitch(FieldId fieldId, const SwitchField& field,
                                     bool inElement, SymId start, SymId end);
    virtual void checkListEnd(bool inElement, yy::location loc);

    // --- shared machinery ---

    // Every instantiate function receives the node's two boundary symbols and
    // returns a node whose start and end are exactly those. Every node relates
    // the three through `end = start + size`; because Add is invertible, a
    // sequence, whose children pin the end, derives its size from the same
    // relation rather than needing a second shape. A sequence gives each child
    // a pair of shared boundaries.
    std::vector<NodeId> instantiateFieldList(IdList<FieldTag> fields,
                                             bool inElement, SymId start,
                                             SymId end, yy::location loc);
    NodeId instantiateFields(IdList<FieldTag> fields, bool inElement,
                             SymId start, SymId end, yy::location loc);
    NodeId instantiateField(FieldId fieldId, bool inElement, SymId start,
                            SymId end);
    NodeId instantiateSimpleField(FieldId fieldId, const SimpleField& field,
                                  bool inElement, SymId start, SymId end);
    NodeId instantiateCompoundField(FieldId fieldId, const SimpleField& field,
                                    ScopeId scope, bool inElement, SymId start,
                                    SymId end);
    NodeId instantiateFillField(FieldId fieldId, const FillField& field,
                                SymId start, SymId end);

    // Adds a single-node field and relates its boundaries.
    NodeId addFieldNode(Node node, SymId start, SymId end);
    NodeId makeSequence(const std::vector<NodeId>& children, SymId start,
                        SymId end, yy::location loc);
    // A node with children that tile its extent: a sequence or an array.
    NodeId makeContainer(NodePayload payload,
                         const std::vector<NodeId>& children, SymId start,
                         SymId end, yy::location loc);

    // Every node relates its boundaries through its size: `end = start + size`.
    // Add is invertible, so a container whose children define the end derives
    // its size from the same equation; there is no second shape. In DeRez the
    // size must also lie inside the resource.
    void relateNode(SymId start, SymId size, SymId end, yy::location loc);
    // A boundary between two siblings, bounded to the resource in DeRez.
    SymId boundarySym(yy::location loc);
    // A check-only range equation on a boundary or size. Skipped only when
    // there is no resource size (Rez).
    void boundToResource(SymId sym, yy::location loc);
    SymId bareSym(yy::location loc);
    SymId constantInt(std::int32_t value, yy::location loc);

    // Creates an array's count symbol and, when the array is named, registers
    // it under the current subscript path so that `$$CountOf` can refer to it.
    // A declared count is the same fact from the other side: `count ==
    // declared`. Nothing else pins the count until the array resolves.
    SymId makeArrayCount(FieldId fieldId, const ArrayField& field);
    SymId pendingSym(ExprId expr, ScopeId scope, yy::location loc);
    ScopeId makeScope(FieldId field, yy::location loc);
    yy::location fieldLoc(FieldId field) const;

    ResourceInstance& inst;
    Journal& journal;
    std::vector<std::int32_t> path;
    std::map<std::string, std::int32_t, NameLess> indices;
    std::vector<PendingExpr> pending;
    std::optional<std::uint64_t> resourceBits;
    // Suppress the implicit trailing `align byte`, so the declared fields end
    // exactly at the root end. Requires an anchored root end (DeRez).
    bool assumeByteAlignedEnd = false;
};

// Replace `hole` among `parent`'s children with `replacements`, rewriting the
// parent's journaled child run and detaching the hole. The old node stays in
// the arena, unreferenced; its equations remain consistent because the
// replacements sit on its boundaries.
void replaceChild(ResourceInstance& inst, Journal& journal, NodeId parent,
                  NodeId hole, std::span<const NodeId> replacements);
void replaceChild(ResourceInstance& inst, Journal& journal, NodeId parent,
                  NodeId hole, NodeId replacement);

#endif // REZ_CORE_LAYOUTBUILDER_H
