#ifndef REZ_CORE_DATACOMPOUNDLAYOUTBUILDER_H
#define REZ_CORE_DATACOMPOUNDLAYOUTBUILDER_H

#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "Core/LayoutBuilder.h"
#include "Core/Model.h"

// Position in a DataCompound token stream.
struct Cursor
{
    const std::vector<DataToken>* tokens = nullptr;
    std::size_t pos = 0;

    bool atEnd() const;
    bool isComma() const;
    bool isSemicolon() const;
    void skipSeparators();
    const DataItem& takeItem(yy::location loc);
    const DataItem& takeItemInElement(yy::location loc);
    void consumeDelimiter();
};

// Layout builder driven by a parsed DataCompound (the body of a Rez resource).
// Consumes values, instantiates array elements and switch cases, and registers
// count symbols, including the declared count's equation.
class DataCompoundLayoutBuilder : public LayoutBuilder
{
public:
    DataCompoundLayoutBuilder(ResourceInstance& inst, Journal& journal,
                              DataId body);

protected:
    yy::location rootLocation(const TypeDefinition& type) override;
    ExprId takeValue(const SimpleField& field, ScopeId scope,
                     bool inElement) override;
    std::vector<ExprId> takeCompound(const SimpleField& field, ScopeId scope,
                                     bool inElement) override;
    NodeId instantiateArray(FieldId fieldId, const ArrayField& field,
                            bool inElement, SymId start, SymId end) override;
    NodeId instantiateSwitch(FieldId fieldId, const SwitchField& field,
                             bool inElement, SymId start, SymId end) override;
    void checkListEnd(bool inElement, yy::location loc) override;

private:
    std::uint32_t countSlots(IdList<FieldTag> fields) const;
    ExprId resolveNamedValue(ExprId expr, ScopeId scope, int depth);
    std::vector<ExprId> compoundComponents(DataId compound, yy::location loc);
    const DataItem& takeItem(bool inElement, yy::location loc);

    DataId body;
    Cursor cur;
};

#endif // REZ_CORE_DATACOMPOUNDLAYOUTBUILDER_H
