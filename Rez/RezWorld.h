#ifndef REZWORLD_H
#define REZWORLD_H

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "Core/Model.h"
#include "ResSpec.h"
#include "ResourceFork.h"
#include "TypeSpec.h"

class Diagnostic;

class RezWorld
{
    friend class RezParser;

    rez::Program program;
    Resources resources;

    // Parser build state. Field lists and switch cases are collected into
    // temporary vectors; on close, their direct child IDs are copied into
    // Program::fieldChildren and represented by a FieldRange.
    std::vector<std::vector<rez::FieldId>> fieldLists;
    std::vector<TypeSpec> typeSpecs;

    struct ArrayBuilder
    {
        bool wide = false;
        std::string name;
        rez::ExprId count = rez::noExpr;
        yy::location loc;
    };
    std::vector<ArrayBuilder> arrayBuilders;
    std::vector<std::vector<rez::SwitchCase>> switchBuilders;

    struct FunctionCall
    {
        std::string name;
        std::vector<rez::ExprId> args;
        yy::location loc;
    };
    std::vector<FunctionCall> functionCalls;

public:
    RezWorld();

    // --- expressions ---
    rez::ExprId addExpr(rez::Expr e) { return program.exprs.add(std::move(e)); }
    rez::ExprId addIntExpr(std::int32_t value, yy::location loc);
    rez::ExprId addStringExpr(std::string value, yy::location loc);
    rez::ExprId addBinaryExpr(rez::BinOp op, rez::ExprId a, rez::ExprId b,
                              yy::location loc);
    rez::ExprId addUnaryExpr(rez::UnOp op, rez::ExprId a, yy::location loc);
    rez::ExprId addIdentifierExpr(const rez::IdentifierRef& ref);
    rez::ExprId addCountOfExpr(const rez::IdentifierRef& ref, yy::location loc);
    rez::ExprId addArrayIndexExpr(const rez::IdentifierRef& ref, yy::location loc);
    rez::ExprId addPeekExpr(rez::ExprId address, rez::ExprId offset,
                            rez::ExprId width, yy::location loc);
    rez::ExprId addReadExpr(rez::ExprId filename, yy::location loc);
    rez::ExprId addPackedSizeExpr(rez::ExprId start, rez::ExprId rowBytes,
                                  rez::ExprId rowCount, yy::location loc);
    rez::ExprId addCompoundExpr(std::vector<rez::ExprId> items, yy::location loc);

    void beginFunctionCall(std::string name, yy::location loc);
    void addFunctionArgument(rez::ExprId arg);
    rez::IdentifierRef endFunctionCall();

    // --- type definitions ---
    void beginType(TypeSpec spec);
    void endType(yy::location loc);
    void addTypeAlias(TypeSpec alias, TypeSpec target, yy::location loc);
    const rez::TypeDefinition* getTypeDefinition(ResType type, int id,
                                                 yy::location loc);

    // --- field lists ---
    void beginFieldList();
    void addFieldToCurrent(rez::FieldId field);
    void addLabelToCurrent(const std::string& name, yy::location loc);
    rez::FieldRange endFieldList();

    rez::FieldId addSimpleField(std::shared_ptr<rez::SimpleField> field,
                                yy::location loc);
    rez::FieldId addLabelField(const std::string& name, yy::location loc);
    void addNamedValue(rez::SimpleField& field, const std::string& name);
    void addNamedValue(rez::SimpleField& field, const std::string& name,
                       rez::ExprId value);
    rez::FieldId addFillField(rez::FillUnit unit, rez::ExprId count,
                              bool align, yy::location loc);

    void beginArray(bool wide, std::string name, rez::ExprId count,
                    yy::location loc);
    rez::FieldId endArray(yy::location loc);

    void beginSwitch();
    void beginCase();
    void endCase(const std::string& name, yy::location loc);
    rez::FieldId endSwitch(yy::location loc);

    // --- resource bodies ---
    rez::DataId addCompound(std::shared_ptr<rez::DataCompound> compound);
    rez::ExprId compoundToExpr(rez::DataId id, yy::location loc);

    // --- constant evaluation for resource specs ---
    std::int32_t evaluateConstantInt(rez::ExprId expr, yy::location loc);
    std::string evaluateConstantString(rez::ExprId expr, yy::location loc);

    // --- resources ---
    void addResource(ResSpec spec, rez::DataId body, yy::location loc);
    void addData(ResSpec spec, const std::string& data, yy::location loc);

    Resources& getResources() { return resources; }
    rez::Program& getProgram() { return program; }

    bool verboseFlag;
    bool hadErrors;
    // In types-only mode the parser records type definitions but ignores
    // resource/data statements. DeRez uses this to load type files without
    // compiling their resources.
    bool typesOnly = false;
    std::size_t maxResourceSize = std::size_t(16) * 1024 * 1024;

    void problem(Diagnostic d);
};

#endif // REZWORLD_H
