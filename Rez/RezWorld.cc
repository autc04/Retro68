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

int constantInt(const rez::Program& program, rez::ExprId id, RezWorld& world);

int applyBinary(rez::BinOp op, int a, int b, RezWorld& world, yy::location loc)
{
    std::uint32_t ua = static_cast<std::uint32_t>(a);
    std::uint32_t ub = static_cast<std::uint32_t>(b);

    switch(op)
    {
        case rez::BinOp::Xor: return static_cast<std::int32_t>(ua ^ ub);
        case rez::BinOp::Or:  return static_cast<std::int32_t>(ua | ub);
        case rez::BinOp::And: return static_cast<std::int32_t>(ua & ub);
        case rez::BinOp::Shl: return static_cast<std::int32_t>(ua << b);
        case rez::BinOp::Shr: return static_cast<std::int32_t>(ua >> b);
        case rez::BinOp::Eq:  return a == b;
        case rez::BinOp::Ne:  return a != b;
        case rez::BinOp::Lt:  return a < b;
        case rez::BinOp::Le:  return a <= b;
        case rez::BinOp::Gt:  return a > b;
        case rez::BinOp::Ge:  return a >= b;
        case rez::BinOp::Add: return static_cast<std::int32_t>(ua + ub);
        case rez::BinOp::Sub: return static_cast<std::int32_t>(ua - ub);
        case rez::BinOp::Mul: return static_cast<std::int32_t>(ua * ub);
        case rez::BinOp::Div:
            if(b == 0)
            {
                world.problem(Diagnostic(Diagnostic::error,
                                         "division by zero", loc));
                return 0;
            }
            return a / b;
        case rez::BinOp::Mod:
            if(b == 0)
            {
                world.problem(Diagnostic(Diagnostic::error,
                                         "division by zero", loc));
                return 0;
            }
            return a % b;
        case rez::BinOp::Concat:
            break;
    }

    world.problem(Diagnostic(Diagnostic::error,
                             "expected a constant integer expression", loc));
    throw ConstantEvalFailure{};
}

int constantInt(const rez::Program& program, rez::ExprId id, RezWorld& world)
{
    const rez::Expr& e = program.exprs[id];
    switch(e.kind)
    {
        case rez::ExprKind::IntLit:
            return e.intValue;

        case rez::ExprKind::Binary:
        {
            int a = constantInt(program, e.args[0], world);
            int b = constantInt(program, e.args[1], world);
            return applyBinary(e.binOp, a, b, world, e.loc);
        }

        case rez::ExprKind::Unary:
        {
            int a = constantInt(program, e.args[0], world);
            return e.unOp == rez::UnOp::Neg
                       ? static_cast<std::int32_t>(-static_cast<std::uint32_t>(a))
                       : static_cast<std::int32_t>(~static_cast<std::uint32_t>(a));
        }

        default:
            world.problem(Diagnostic(Diagnostic::error,
                                     "expected a constant expression", e.loc));
            throw ConstantEvalFailure{};
    }
}

std::string constantString(const rez::Program& program, rez::ExprId id,
                           RezWorld& world)
{
    const rez::Expr& e = program.exprs[id];
    if(e.kind == rez::ExprKind::StringLit)
        return e.text;
    if(e.kind == rez::ExprKind::Binary && e.binOp == rez::BinOp::Concat)
        return constantString(program, e.args[0], world)
             + constantString(program, e.args[1], world);
    if(e.kind == rez::ExprKind::ReadFile)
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

rez::ExprId RezWorld::addIntExpr(std::int32_t value, yy::location loc)
{
    rez::Expr e;
    e.kind = rez::ExprKind::IntLit;
    e.loc = std::move(loc);
    e.intValue = value;
    return addExpr(std::move(e));
}

rez::ExprId RezWorld::addStringExpr(std::string value, yy::location loc)
{
    rez::Expr e;
    e.kind = rez::ExprKind::StringLit;
    e.loc = std::move(loc);
    e.text = std::move(value);
    return addExpr(std::move(e));
}

rez::ExprId RezWorld::addBinaryExpr(rez::BinOp op, rez::ExprId a, rez::ExprId b,
                                    yy::location loc)
{
    rez::Expr e;
    e.kind = rez::ExprKind::Binary;
    e.loc = std::move(loc);
    e.binOp = op;
    e.args = {a, b};
    return addExpr(std::move(e));
}

rez::ExprId RezWorld::addUnaryExpr(rez::UnOp op, rez::ExprId a, yy::location loc)
{
    rez::Expr e;
    e.kind = rez::ExprKind::Unary;
    e.loc = std::move(loc);
    e.unOp = op;
    e.args = {a};
    return addExpr(std::move(e));
}

rez::ExprId RezWorld::addIdentifierExpr(const rez::IdentifierRef& ref)
{
    rez::Expr e;
    e.kind = rez::ExprKind::Identifier;
    e.loc = ref.loc;
    e.text = ref.name;
    e.args = ref.args;
    return addExpr(std::move(e));
}

rez::ExprId RezWorld::addCountOfExpr(const rez::IdentifierRef& ref,
                                     yy::location loc)
{
    rez::Expr e;
    e.kind = rez::ExprKind::CountOf;
    e.loc = std::move(loc);
    e.text = ref.name;
    e.args = ref.args;
    return addExpr(std::move(e));
}

rez::ExprId RezWorld::addArrayIndexExpr(const rez::IdentifierRef& ref,
                                        yy::location loc)
{
    rez::Expr e;
    e.kind = rez::ExprKind::ArrayIndex;
    e.loc = std::move(loc);
    e.text = ref.name;
    e.args = ref.args;
    return addExpr(std::move(e));
}

rez::ExprId RezWorld::addPeekExpr(rez::ExprId address, rez::ExprId offset,
                                  rez::ExprId width, yy::location loc)
{
    rez::Expr e;
    e.kind = rez::ExprKind::Peek;
    e.loc = std::move(loc);
    e.args = {address, offset, width};
    return addExpr(std::move(e));
}

rez::ExprId RezWorld::addReadExpr(rez::ExprId filename, yy::location loc)
{
    rez::Expr e;
    e.kind = rez::ExprKind::ReadFile;
    e.loc = std::move(loc);
    e.args = {filename};
    return addExpr(std::move(e));
}

rez::ExprId RezWorld::addPackedSizeExpr(rez::ExprId start, rez::ExprId rowBytes,
                                        rez::ExprId rowCount, yy::location loc)
{
    rez::Expr e;
    e.kind = rez::ExprKind::PackedSize;
    e.loc = std::move(loc);
    e.args = {start, rowBytes, rowCount};
    return addExpr(std::move(e));
}

rez::ExprId RezWorld::addCompoundExpr(std::vector<rez::ExprId> items,
                                      yy::location loc)
{
    rez::Expr e;
    e.kind = rez::ExprKind::Compound;
    e.loc = std::move(loc);
    e.args = std::move(items);
    return addExpr(std::move(e));
}

void RezWorld::beginFunctionCall(std::string name, yy::location loc)
{
    functionCalls.push_back(FunctionCall{std::move(name), {}, std::move(loc)});
}

void RezWorld::addFunctionArgument(rez::ExprId arg)
{
    functionCalls.back().args.push_back(arg);
}

rez::IdentifierRef RezWorld::endFunctionCall()
{
    FunctionCall call = std::move(functionCalls.back());
    functionCalls.pop_back();
    return rez::IdentifierRef{std::move(call.name), std::move(call.args),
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
    rez::FieldRange range = endFieldList();
    TypeSpec spec = typeSpecs.back();
    typeSpecs.pop_back();
    program.types[spec] = rez::TypeDefinition{range};
    if(verboseFlag)
        std::cout << "TYPE " << spec << std::endl;
}

void RezWorld::addTypeAlias(TypeSpec alias, TypeSpec target, yy::location loc)
{
    const rez::TypeDefinition* def =
        getTypeDefinition(target.getType(), target.getID(), loc);
    if(!def)
        return;

    rez::TypeDefinition copy = *def;
    program.types[alias] = copy;
    if(verboseFlag)
        std::cout << "TYPE " << alias << std::endl;
}

const rez::TypeDefinition* RezWorld::getTypeDefinition(ResType type, int id,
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

void RezWorld::addFieldToCurrent(rez::FieldId field)
{
    fieldLists.back().push_back(field);
}

void RezWorld::addLabelToCurrent(const std::string& name, yy::location loc)
{
    addFieldToCurrent(addLabelField(name, std::move(loc)));
}

rez::FieldRange RezWorld::endFieldList()
{
    std::vector<rez::FieldId> fields = std::move(fieldLists.back());
    fieldLists.pop_back();

    rez::FieldRange range;
    range.first = static_cast<std::uint32_t>(program.fieldChildren.size());
    range.count = static_cast<std::uint32_t>(fields.size());
    program.fieldChildren.insert(program.fieldChildren.end(),
                                 fields.begin(), fields.end());
    return range;
}

rez::FieldId RezWorld::addSimpleField(std::shared_ptr<rez::SimpleField> field,
                                      yy::location loc)
{
    field->loc = std::move(loc);
    return program.fields.add(rez::Field{std::move(*field)});
}

rez::FieldId RezWorld::addLabelField(const std::string& name, yy::location loc)
{
    return program.fields.add(rez::LabelField{name, std::move(loc)});
}

void RezWorld::addNamedValue(rez::SimpleField& field, const std::string& name)
{
    rez::ExprId value;
    if(field.lastNamedValue.valid())
        value = addBinaryExpr(rez::BinOp::Add, field.lastNamedValue,
                              addIntExpr(1, field.loc), field.loc);
    else
        value = addIntExpr(0, field.loc);

    field.namedValues.emplace_back(name, value);
    field.lastNamedValue = value;
}

void RezWorld::addNamedValue(rez::SimpleField& field, const std::string& name,
                             rez::ExprId value)
{
    field.namedValues.emplace_back(name, value);
    field.lastNamedValue = value;
}

rez::FieldId RezWorld::addFillField(rez::FillUnit unit, rez::ExprId count,
                                    bool align, yy::location loc)
{
    return program.fields.add(rez::FillField{unit, count, align, std::move(loc)});
}

// ---------------------------------------------------------------------------
// Arrays and switches
// ---------------------------------------------------------------------------

void RezWorld::beginArray(bool wide, std::string name, rez::ExprId count,
                          yy::location loc)
{
    arrayBuilders.push_back(ArrayBuilder{wide, std::move(name), count,
                                         std::move(loc)});
    beginFieldList();
}

rez::FieldId RezWorld::endArray(yy::location loc)
{
    rez::FieldRange fields = endFieldList();
    ArrayBuilder builder = std::move(arrayBuilders.back());
    arrayBuilders.pop_back();

    return program.fields.add(rez::ArrayField{builder.name, builder.count,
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
    rez::FieldRange fields = endFieldList();
    switchBuilders.back().push_back(rez::SwitchCase{name, fields, std::move(loc)});
}

rez::FieldId RezWorld::endSwitch(yy::location loc)
{
    std::vector<rez::SwitchCase> cases = std::move(switchBuilders.back());
    switchBuilders.pop_back();
    return program.fields.add(rez::SwitchField{std::move(cases), std::move(loc)});
}

// ---------------------------------------------------------------------------
// Resource bodies and resources
// ---------------------------------------------------------------------------

rez::DataId RezWorld::addCompound(std::shared_ptr<rez::DataCompound> compound)
{
    return program.data.add(std::move(*compound));
}

rez::ExprId RezWorld::compoundToExpr(rez::DataId id, yy::location loc)
{
    std::vector<rez::ExprId> items;
    for(const rez::DataToken& token : program.data[id].tokens)
    {
        if(token.kind != rez::DataTokenKind::Item)
            continue;
        if(token.item.kind != rez::DataItemKind::Expr)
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

std::int32_t RezWorld::evaluateConstantInt(rez::ExprId expr, yy::location loc)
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

std::string RezWorld::evaluateConstantString(rez::ExprId expr, yy::location loc)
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

void RezWorld::addResource(ResSpec spec, rez::DataId body, yy::location loc)
{
    if(typesOnly)
        return;

    if(verboseFlag)
        std::cout << "RESOURCE " << spec.type() << "(" << spec.id() << ", \""
                  << spec.name() << "\"" << spec.attr() << ")" << std::endl;

    const rez::TypeDefinition* def =
        getTypeDefinition(spec.type(), spec.id(), loc);
    if(!def)
        return;

    rez::CompileResult result = rez::compileResource(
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
