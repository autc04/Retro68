#ifndef REZWORLD_H
#define REZWORLD_H

#include <cstddef>
#include <cstdint>
#include <memory>
#include <set>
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

    Program program;
    Resources resources;

    // Parser build state. Field lists and switch cases are collected into
    // temporary vectors; on close, their direct child IDs are appended to
    // Program::fieldChildren as one IdList.
    std::vector<std::vector<FieldId>> fieldLists;
    std::vector<TypeSpec> typeSpecs;

    struct ArrayBuilder
    {
        bool wide = false;
        std::string name;
        ExprId count = noExpr;
        yy::location loc;
    };
    std::vector<ArrayBuilder> arrayBuilders;
    std::vector<std::vector<SwitchCase>> switchBuilders;

    struct FunctionCall
    {
        std::string name;
        std::vector<ExprId> args;
        yy::location loc;
    };
    std::vector<FunctionCall> functionCalls;

    // Locations point at their filename rather than owning it. Intern the
    // names here so they outlive the lexer that produced them: stored
    // locations (AST nodes, diagnostics) outlive it. Set nodes are stable, so
    // interning once per token is cheap and the set does not grow.
    std::set<std::string> filenames;

public:
    RezWorld();

    const std::string* internFilename(const std::string& name);

    // --- expressions ---
    ExprId addExpr(Expr e) { return program.exprs.add(std::move(e)); }
    ExprId addIntExpr(std::int32_t value, yy::location loc);
    ExprId addStringExpr(std::string value, yy::location loc);
    ExprId addBinaryExpr(BinOp op, ExprId a, ExprId b,
                              yy::location loc);
    ExprId addUnaryExpr(UnOp op, ExprId a, yy::location loc);
    ExprId addIdentifierExpr(const IdentifierRef& ref);
    ExprId addCountOfExpr(const IdentifierRef& ref, yy::location loc);
    ExprId addArrayIndexExpr(const IdentifierRef& ref, yy::location loc);
    ExprId addPeekExpr(ExprId address, ExprId offset,
                            ExprId width, yy::location loc);
    ExprId addReadExpr(ExprId filename, yy::location loc);
    ExprId addPackedSizeExpr(ExprId start, ExprId rowBytes,
                                  ExprId rowCount, yy::location loc);
    ExprId addCompoundExpr(std::vector<ExprId> items, yy::location loc);

    void beginFunctionCall(std::string name, yy::location loc);
    void addFunctionArgument(ExprId arg);
    IdentifierRef endFunctionCall();

    // --- type definitions ---
    void beginType(TypeSpec spec);
    void endType(yy::location loc);
    void addTypeAlias(TypeSpec alias, TypeSpec target, yy::location loc);
    const TypeDefinition* getTypeDefinition(ResType type, int id,
                                                 yy::location loc);

    // --- field lists ---
    void beginFieldList();
    void addFieldToCurrent(FieldId field);
    void addLabelToCurrent(const std::string& name, yy::location loc);
    IdList<FieldTag> endFieldList();

    FieldId addSimpleField(std::shared_ptr<SimpleField> field,
                                yy::location loc);
    FieldId addLabelField(const std::string& name, yy::location loc);
    void addNamedValue(SimpleField& field, const std::string& name);
    void addNamedValue(SimpleField& field, const std::string& name,
                       ExprId value);
    FieldId addFillField(FillUnit unit, ExprId count,
                              bool align, yy::location loc);

    void beginArray(bool wide, std::string name, ExprId count,
                    yy::location loc);
    FieldId endArray(yy::location loc);

    void beginSwitch();
    void beginCase();
    void endCase(const std::string& name, yy::location loc);
    FieldId endSwitch(yy::location loc);

    // --- resource bodies ---
    DataId addCompound(std::shared_ptr<DataCompound> compound);
    ExprId compoundToExpr(DataId id, yy::location loc);

    // --- constant evaluation for resource specs ---
    std::int32_t evaluateConstantInt(ExprId expr, yy::location loc);
    std::string evaluateConstantString(ExprId expr, yy::location loc);

    // --- resources ---
    void addResource(ResSpec spec, DataId body, yy::location loc);
    void addData(ResSpec spec, const std::string& data, yy::location loc);

    Resources& getResources() { return resources; }
    Program& getProgram() { return program; }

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
