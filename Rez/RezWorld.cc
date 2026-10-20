#include "RezWorld.h"

#include <algorithm>
#include <fstream>
#include <iostream>
#include <iterator>
#include <utility>

#include "Core/Compile.h"
#include "Diagnostic.h"

namespace
{

struct ConstantEvalFailure {};

int constantInt(const Program& program, ExprId id, RezWorld& world);

int applyBinary(BinOp op, int a, int b, RezWorld& world, yy::location loc)
{
    std::uint32_t ua = static_cast<std::uint32_t>(a);
    std::uint32_t ub = static_cast<std::uint32_t>(b);

    switch(op)
    {
        case BinOp::Xor: return static_cast<std::int32_t>(ua ^ ub);
        case BinOp::Or:  return static_cast<std::int32_t>(ua | ub);
        case BinOp::And: return static_cast<std::int32_t>(ua & ub);
        case BinOp::Shl: return static_cast<std::int32_t>(ua << b);
        case BinOp::Shr: return static_cast<std::int32_t>(ua >> b);
        case BinOp::Eq:  return a == b;
        case BinOp::Ne:  return a != b;
        case BinOp::Lt:  return a < b;
        case BinOp::Le:  return a <= b;
        case BinOp::Gt:  return a > b;
        case BinOp::Ge:  return a >= b;
        case BinOp::Add: return static_cast<std::int32_t>(ua + ub);
        case BinOp::Sub: return static_cast<std::int32_t>(ua - ub);
        case BinOp::Mul: return static_cast<std::int32_t>(ua * ub);
        case BinOp::Div:
            if(b == 0)
            {
                world.problem(Diagnostic(Diagnostic::error,
                                         "division by zero", loc));
                return 0;
            }
            return a / b;
        case BinOp::Mod:
            if(b == 0)
            {
                world.problem(Diagnostic(Diagnostic::error,
                                         "division by zero", loc));
                return 0;
            }
            return a % b;
        case BinOp::Concat:
            break;
    }

    world.problem(Diagnostic(Diagnostic::error,
                             "expected a constant integer expression", loc));
    throw ConstantEvalFailure{};
}

int constantInt(const Program& program, ExprId id, RezWorld& world)
{
    const Expr& e = program.exprs[id];
    switch(e.kind)
    {
        case ExprKind::IntLit:
            return e.intValue;

        case ExprKind::Binary:
        {
            int a = constantInt(program, e.args[0], world);
            int b = constantInt(program, e.args[1], world);
            return applyBinary(e.binOp, a, b, world, e.loc);
        }

        case ExprKind::Unary:
        {
            int a = constantInt(program, e.args[0], world);
            return e.unOp == UnOp::Neg
                       ? static_cast<std::int32_t>(-static_cast<std::uint32_t>(a))
                       : static_cast<std::int32_t>(~static_cast<std::uint32_t>(a));
        }

        default:
            world.problem(Diagnostic(Diagnostic::error,
                                     "expected a constant expression", e.loc));
            throw ConstantEvalFailure{};
    }
}

std::string constantString(const Program& program, ExprId id,
                           RezWorld& world)
{
    const Expr& e = program.exprs[id];
    if(e.kind == ExprKind::StringLit)
        return e.text;
    if(e.kind == ExprKind::Binary && e.binOp == BinOp::Concat)
        return constantString(program, e.args[0], world)
             + constantString(program, e.args[1], world);
    if(e.kind == ExprKind::ReadFile)
    {
        std::string filename = constantString(program, e.args[0], world);
        std::ifstream in(filename, std::ios::binary);
        if(!in)
        {
            world.problem(Diagnostic(Diagnostic::error,
                                     "could not $$read file " + filename, e.loc));
            throw ConstantEvalFailure{};
        }
        return std::string(std::istreambuf_iterator<char>(in),
                           std::istreambuf_iterator<char>());
    }

    world.problem(Diagnostic(Diagnostic::error,
                             "expected a constant string expression", e.loc));
    throw ConstantEvalFailure{};
}

} // namespace

RezWorld::RezWorld()
    : verboseFlag(false), hadErrors(false)
{
}

// ---------------------------------------------------------------------------
// Expressions
// ---------------------------------------------------------------------------

ExprId RezWorld::addIntExpr(std::int32_t value, yy::location loc)
{
    Expr e;
    e.kind = ExprKind::IntLit;
    e.loc = std::move(loc);
    e.intValue = value;
    return addExpr(std::move(e));
}

ExprId RezWorld::addStringExpr(std::string value, yy::location loc)
{
    Expr e;
    e.kind = ExprKind::StringLit;
    e.loc = std::move(loc);
    e.text = std::move(value);
    return addExpr(std::move(e));
}

ExprId RezWorld::addBinaryExpr(BinOp op, ExprId a, ExprId b,
                                    yy::location loc)
{
    Expr e;
    e.kind = ExprKind::Binary;
    e.loc = std::move(loc);
    e.binOp = op;
    e.args = {a, b};
    return addExpr(std::move(e));
}

ExprId RezWorld::addUnaryExpr(UnOp op, ExprId a, yy::location loc)
{
    Expr e;
    e.kind = ExprKind::Unary;
    e.loc = std::move(loc);
    e.unOp = op;
    e.args = {a};
    return addExpr(std::move(e));
}

ExprId RezWorld::addIdentifierExpr(const IdentifierRef& ref)
{
    Expr e;
    e.kind = ExprKind::Identifier;
    e.loc = ref.loc;
    e.text = ref.name;
    e.args = ref.args;
    return addExpr(std::move(e));
}

ExprId RezWorld::addCountOfExpr(const IdentifierRef& ref,
                                     yy::location loc)
{
    Expr e;
    e.kind = ExprKind::CountOf;
    e.loc = std::move(loc);
    e.text = ref.name;
    e.args = ref.args;
    return addExpr(std::move(e));
}

ExprId RezWorld::addArrayIndexExpr(const IdentifierRef& ref,
                                        yy::location loc)
{
    Expr e;
    e.kind = ExprKind::ArrayIndex;
    e.loc = std::move(loc);
    e.text = ref.name;
    e.args = ref.args;
    return addExpr(std::move(e));
}

ExprId RezWorld::addPeekExpr(ExprId address, ExprId offset,
                                  ExprId width, yy::location loc)
{
    Expr e;
    e.kind = ExprKind::Peek;
    e.loc = std::move(loc);
    e.args = {address, offset, width};
    return addExpr(std::move(e));
}

ExprId RezWorld::addReadExpr(ExprId filename, yy::location loc)
{
    Expr e;
    e.kind = ExprKind::ReadFile;
    e.loc = std::move(loc);
    e.args = {filename};
    return addExpr(std::move(e));
}

ExprId RezWorld::addPackedSizeExpr(ExprId start, ExprId rowBytes,
                                        ExprId rowCount, yy::location loc)
{
    Expr e;
    e.kind = ExprKind::PackedSize;
    e.loc = std::move(loc);
    e.args = {start, rowBytes, rowCount};
    return addExpr(std::move(e));
}

ExprId RezWorld::addCompoundExpr(std::vector<ExprId> items,
                                      yy::location loc)
{
    Expr e;
    e.kind = ExprKind::Compound;
    e.loc = std::move(loc);
    e.args = std::move(items);
    return addExpr(std::move(e));
}

void RezWorld::beginFunctionCall(std::string name, yy::location loc)
{
    functionCalls.push_back(FunctionCall{std::move(name), {}, std::move(loc)});
}

void RezWorld::addFunctionArgument(ExprId arg)
{
    functionCalls.back().args.push_back(arg);
}

IdentifierRef RezWorld::endFunctionCall()
{
    FunctionCall call = std::move(functionCalls.back());
    functionCalls.pop_back();
    return IdentifierRef{std::move(call.name), std::move(call.args),
                              std::move(call.loc)};
}

// ---------------------------------------------------------------------------
// Type definitions
// ---------------------------------------------------------------------------

void RezWorld::beginType(TypeSpec spec)
{
    typeSpecs.push_back(spec);
    beginFieldList();
}

void RezWorld::endType(yy::location loc)
{
    FieldRange range = endFieldList();
    TypeSpec spec = typeSpecs.back();
    typeSpecs.pop_back();
    program.types[spec] = TypeDefinition{range};
    if(verboseFlag)
        std::cout << "TYPE " << spec << std::endl;
}

void RezWorld::addTypeAlias(TypeSpec alias, TypeSpec target, yy::location loc)
{
    const TypeDefinition* def =
        getTypeDefinition(target.getType(), target.getID(), loc);
    if(!def)
        return;

    TypeDefinition copy = *def;
    program.types[alias] = copy;
    if(verboseFlag)
        std::cout << "TYPE " << alias << std::endl;
}

const TypeDefinition* RezWorld::getTypeDefinition(ResType type, int id,
                                                       yy::location loc)
{
    auto p = program.types.find(TypeSpec(type, id));
    if(p != program.types.end())
        return &p->second;
    p = program.types.find(TypeSpec(type));
    if(p != program.types.end())
        return &p->second;

    problem(Diagnostic(Diagnostic::Severity::error,
                       "Can't find type definition for '" + std::string(type) + "'",
                       loc));
    return nullptr;
}

// ---------------------------------------------------------------------------
// Field lists and fields
// ---------------------------------------------------------------------------

void RezWorld::beginFieldList()
{
    fieldLists.emplace_back();
}

void RezWorld::addFieldToCurrent(FieldId field)
{
    fieldLists.back().push_back(field);
}

void RezWorld::addLabelToCurrent(const std::string& name, yy::location loc)
{
    addFieldToCurrent(addLabelField(name, std::move(loc)));
}

FieldRange RezWorld::endFieldList()
{
    std::vector<FieldId> fields = std::move(fieldLists.back());
    fieldLists.pop_back();

    FieldRange range;
    range.first = static_cast<std::uint32_t>(program.fieldChildren.size());
    range.count = static_cast<std::uint32_t>(fields.size());
    program.fieldChildren.insert(program.fieldChildren.end(),
                                 fields.begin(), fields.end());
    return range;
}

FieldId RezWorld::addSimpleField(std::shared_ptr<SimpleField> field,
                                      yy::location loc)
{
    field->loc = std::move(loc);
    return program.fields.add(Field{std::move(*field)});
}

FieldId RezWorld::addLabelField(const std::string& name, yy::location loc)
{
    return program.fields.add(LabelField{name, std::move(loc)});
}

void RezWorld::addNamedValue(SimpleField& field, const std::string& name)
{
    ExprId value;
    if(field.lastNamedValue.valid())
        value = addBinaryExpr(BinOp::Add, field.lastNamedValue,
                              addIntExpr(1, field.loc), field.loc);
    else
        value = addIntExpr(0, field.loc);

    field.namedValues.emplace_back(name, value);
    field.lastNamedValue = value;
}

void RezWorld::addNamedValue(SimpleField& field, const std::string& name,
                             ExprId value)
{
    field.namedValues.emplace_back(name, value);
    field.lastNamedValue = value;
}

FieldId RezWorld::addFillField(FillUnit unit, ExprId count,
                                    bool align, yy::location loc)
{
    return program.fields.add(FillField{unit, count, align, std::move(loc)});
}

// ---------------------------------------------------------------------------
// Arrays and switches
// ---------------------------------------------------------------------------

void RezWorld::beginArray(bool wide, std::string name, ExprId count,
                          yy::location loc)
{
    arrayBuilders.push_back(ArrayBuilder{wide, std::move(name), count,
                                         std::move(loc)});
    beginFieldList();
}

FieldId RezWorld::endArray(yy::location loc)
{
    FieldRange fields = endFieldList();
    ArrayBuilder builder = std::move(arrayBuilders.back());
    arrayBuilders.pop_back();

    return program.fields.add(ArrayField{builder.name, builder.count,
                                              builder.wide, fields,
                                              std::move(loc)});
}

void RezWorld::beginSwitch()
{
    switchBuilders.emplace_back();
}

void RezWorld::beginCase()
{
    beginFieldList();
}

void RezWorld::endCase(const std::string& name, yy::location loc)
{
    FieldRange fields = endFieldList();
    switchBuilders.back().push_back(SwitchCase{name, fields, std::move(loc)});
}

FieldId RezWorld::endSwitch(yy::location loc)
{
    std::vector<SwitchCase> cases = std::move(switchBuilders.back());
    switchBuilders.pop_back();
    return program.fields.add(SwitchField{std::move(cases), std::move(loc)});
}

// ---------------------------------------------------------------------------
// Resource bodies and resources
// ---------------------------------------------------------------------------

DataId RezWorld::addCompound(std::shared_ptr<DataCompound> compound)
{
    return program.data.add(std::move(*compound));
}

ExprId RezWorld::compoundToExpr(DataId id, yy::location loc)
{
    std::vector<ExprId> items;
    for(const DataToken& token : program.data[id].tokens)
    {
        if(token.kind != DataTokenKind::Item)
            continue;
        if(token.item.kind != DataItemKind::Expr)
        {
            problem(Diagnostic(Diagnostic::error,
                               "expected a value in compound expression",
                               token.item.loc));
            continue;
        }
        items.push_back(token.item.expr);
    }
    return addCompoundExpr(std::move(items), std::move(loc));
}

std::int32_t RezWorld::evaluateConstantInt(ExprId expr, yy::location loc)
{
    try
    {
        return constantInt(program, expr, *this);
    }
    catch(ConstantEvalFailure&)
    {
        (void)loc;
        return 0;
    }
}

std::string RezWorld::evaluateConstantString(ExprId expr, yy::location loc)
{
    try
    {
        return constantString(program, expr, *this);
    }
    catch(ConstantEvalFailure&)
    {
        (void)loc;
        return "";
    }
}

void RezWorld::addResource(ResSpec spec, DataId body, yy::location loc)
{
    if(typesOnly)
        return;

    if(verboseFlag)
        std::cout << "RESOURCE " << spec.type() << "(" << spec.id() << ", \""
                  << spec.name() << "\"" << spec.attr() << ")" << std::endl;

    const TypeDefinition* def =
        getTypeDefinition(spec.type(), spec.id(), loc);
    if(!def)
        return;

    CompileResult result = compileResource(
        program, *def, body,
        [this](const Diagnostic& d) { problem(d); },
        maxResourceSize);

    resources.addResource(Resource(spec.type(), spec.id(), result.data,
                                   spec.name(), spec.attr()));
}

void RezWorld::addData(ResSpec spec, const std::string& data, yy::location loc)
{
    if(typesOnly)
        return;

    if(verboseFlag)
        std::cout << "DATA " << spec.type() << "(" << spec.id() << ", \""
                  << spec.name() << "\"" << spec.attr() << ")" << std::endl;
    resources.addResource(Resource(spec.type(), spec.id(), data, spec.name(),
                                   spec.attr()));
}

void RezWorld::problem(Diagnostic d)
{
    hadErrors = true;
    std::cerr << d << std::endl;
}
