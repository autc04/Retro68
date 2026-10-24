#ifndef REZ_CORE_LAYOUTBUILDER_H
#define REZ_CORE_LAYOUTBUILDER_H

#include <cstdint>
#include <map>
#include <optional>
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
                  std::optional<std::uint64_t> resourceBits = std::nullopt);
    virtual ~LayoutBuilder() = default;

    NodeId build(const TypeDefinition& type);

protected:
    // --- data hooks; the defaults are the schema-only behaviour ---

    virtual yy::location rootLocation(const TypeDefinition& type);
    virtual ExprId takeValue(const SimpleField& field, ScopeId scope,
                             bool inElement);
    virtual std::vector<ExprId> takeCompound(const SimpleField& field,
                                             ScopeId scope, bool inElement);
    virtual NodeId instantiateArray(FieldId fieldId, const ArrayField& field,
                                    bool inElement);
    virtual NodeId instantiateSwitch(FieldId fieldId, const SwitchField& field,
                                     bool inElement);
    virtual void checkListEnd(bool inElement, yy::location loc);

    // --- shared machinery ---

    NodeId instantiateFields(IdList<FieldTag> fields, bool inElement,
                             yy::location loc);
    NodeId instantiateField(FieldId fieldId, bool inElement);
    NodeId instantiateSimpleField(FieldId fieldId, const SimpleField& field,
                                  bool inElement);
    NodeId instantiateCompoundField(FieldId fieldId, const SimpleField& field,
                                    ScopeId scope, bool inElement);
    NodeId instantiateFillField(FieldId fieldId, const FillField& field);
    NodeId instantiateHole(FieldId fieldId, bool isArray, yy::location loc);

    NodeId addNode(Node node);
    NodeId makeSequence(const std::vector<NodeId>& children, yy::location loc);
    SymId bareSym(yy::location loc);
    SymId constantInt(std::int32_t value, yy::location loc);
    SymId pendingSym(ExprId expr, ScopeId scope, yy::location loc);
    ScopeId makeScope(FieldId field, yy::location loc);
    yy::location fieldLoc(FieldId field) const;

    ResourceInstance& inst;
    Journal& journal;
    std::vector<std::int32_t> path;
    std::map<std::string, std::int32_t> indices;
    std::vector<PendingExpr> pending;
    std::optional<std::uint64_t> resourceBits;
};

#endif // REZ_CORE_LAYOUTBUILDER_H
