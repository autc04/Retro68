#include "Core/Eval.h"

#include <fstream>
#include <iterator>
#include <utility>

namespace
{

[[noreturn]] void evalFail(std::string message, yy::location loc)
{
    throw EvalError(std::move(message), std::move(loc));
}

} // namespace

std::int32_t toInt(const Value& v, yy::location loc)
{
    if(!isInt(v))
        evalFail("expected an integer", std::move(loc));
    return asInt(v);
}

const std::string& toString(const Value& v, yy::location loc)
{
    if(!isString(v))
        evalFail("expected a string", std::move(loc));
    return asString(v);
}

Value applyUnary(UnOp op, Value a, yy::location loc)
{
    std::int32_t v = toInt(a, loc);
    if(op == UnOp::Neg)
        return Value{static_cast<std::int32_t>(-static_cast<std::uint32_t>(v))};
    return Value{static_cast<std::int32_t>(~static_cast<std::uint32_t>(v))};
}

Value applyBinary(BinOp op, Value a, Value b, yy::location loc)
{
    if(op == BinOp::Concat)
        return Value{toString(a, loc) + toString(b, loc)};

    std::int32_t x = toInt(a, loc);
    std::int32_t y = toInt(b, loc);
    std::uint32_t ux = static_cast<std::uint32_t>(x);
    std::uint32_t uy = static_cast<std::uint32_t>(y);

    switch(op)
    {
        case BinOp::Xor: return Value{static_cast<std::int32_t>(ux ^ uy)};
        case BinOp::Or:  return Value{static_cast<std::int32_t>(ux | uy)};
        case BinOp::And: return Value{static_cast<std::int32_t>(ux & uy)};
        case BinOp::Shl:
            if(y < 0 || y > 31)
                evalFail("shift count out of range", loc);
            return Value{static_cast<std::int32_t>(ux << y)};
        case BinOp::Shr:
            if(y < 0 || y > 31)
                evalFail("shift count out of range", loc);
            return Value{static_cast<std::int32_t>(ux >> y)};
        case BinOp::Eq:  return Value{x == y ? 1 : 0};
        case BinOp::Ne:  return Value{x != y ? 1 : 0};
        case BinOp::Lt:  return Value{x < y ? 1 : 0};
        case BinOp::Le:  return Value{x <= y ? 1 : 0};
        case BinOp::Gt:  return Value{x > y ? 1 : 0};
        case BinOp::Ge:  return Value{x >= y ? 1 : 0};
        case BinOp::Add: return Value{static_cast<std::int32_t>(ux + uy)};
        case BinOp::Sub: return Value{static_cast<std::int32_t>(ux - uy)};
        case BinOp::Mul: return Value{static_cast<std::int32_t>(ux * uy)};
        case BinOp::Div:
            if(y == 0)
                evalFail("division by zero", loc);
            return Value{static_cast<std::int32_t>(x / y)};
        case BinOp::Mod:
            if(y == 0)
                evalFail("division by zero", loc);
            return Value{static_cast<std::int32_t>(x % y)};
        case BinOp::Concat:
            break;
    }
    evalFail("invalid binary operation", loc);
}

std::vector<std::int32_t> ExprEvaluator::subscripts(const Expr& e,
                                                    const Scope& scope,
                                                    int depth) const
{
    if(e.args.empty())
        return scope.path;

    std::vector<std::int32_t> result;
    result.reserve(e.args.size());
    for(ExprId arg : e.args)
        result.push_back(toInt(eval(arg, scope, depth + 1), e.loc));
    return result;
}

Value ExprEvaluator::evalIdentifier(const Expr& e, const Scope& scope,
                                    int depth) const
{
    // A field-local named value shadows a label of the same name.
    if(e.args.empty() && scope.field.valid())
    {
        const Field& field = program.field(scope.field);
        if(const auto *simple = std::get_if<SimpleField>(&field))
            for(const auto& named : simple->namedValues)
                if(named.first == e.text)
                    return eval(named.second, scope, depth + 1);
    }

    // Exact match, then walk out of enclosing arrays.
    std::vector<std::int32_t> key = subscripts(e, scope, depth);
    for(;;)
    {
        if(auto value = services.label(e.text, key))
            return Value{*value};

        if(e.args.empty() && !key.empty())
        {
            key.pop_back();
            continue;
        }
        break;
    }

    throw UnknownValue("label \"" + e.text + "\" is not defined", e.loc);
}

Value ExprEvaluator::evalCountOf(const Expr& e, const Scope& scope,
                                 int depth) const
{
    std::vector<std::int32_t> key = subscripts(e, scope, depth);
    for(;;)
    {
        if(auto value = services.count(e.text, key))
            return Value{*value};

        if(key.empty())
            break;
        key.pop_back();
    }

    throw UnknownValue("unknown array \"" + e.text + "\"", e.loc);
}

Value ExprEvaluator::eval(ExprId id, const Scope& scope, int depth) const
{
    if(depth > 256)
        evalFail("expression nesting too deep", program.exprs[id].loc);

    const Expr& e = program.exprs[id];
    switch(e.kind)
    {
        case ExprKind::IntLit:
            return Value{e.intValue};

        case ExprKind::StringLit:
            return Value{e.text};

        case ExprKind::Compound:
            evalFail("compound value used as a scalar", e.loc);

        case ExprKind::Binary:
        {
            Value a = eval(e.args[0], scope, depth + 1);
            Value b = eval(e.args[1], scope, depth + 1);
            return applyBinary(e.binOp, std::move(a), std::move(b), e.loc);
        }

        case ExprKind::Unary:
            return applyUnary(e.unOp, eval(e.args[0], scope, depth + 1), e.loc);

        case ExprKind::Identifier:
            return evalIdentifier(e, scope, depth);

        case ExprKind::CountOf:
            return evalCountOf(e, scope, depth);

        case ExprKind::ArrayIndex:
        {
            auto it = scope.indices.find(e.text);
            return Value{it == scope.indices.end() ? 0 : it->second};
        }

        case ExprKind::Peek:
        {
            std::int32_t address =
                toInt(eval(e.args[0], scope, depth + 1), e.loc);
            std::int32_t offset =
                toInt(eval(e.args[1], scope, depth + 1), e.loc);
            std::int32_t width =
                toInt(eval(e.args[2], scope, depth + 1), e.loc);

            return Value{services.peek(static_cast<std::int64_t>(address)
                                           + offset,
                                       width, e.loc)};
        }

        case ExprKind::ReadFile:
        {
            std::string filename =
                toString(eval(e.args[0], scope, depth + 1), e.loc);
            std::ifstream in(filename, std::ios::binary);
            if(!in)
                evalFail("could not $$read file " + filename, e.loc);
            return Value{std::string(std::istreambuf_iterator<char>(in),
                                     std::istreambuf_iterator<char>())};
        }

        case ExprKind::PackedSize:
            evalFail("$$PackedSize is only supported when decompiling", e.loc);
    }
    evalFail("unsupported expression", e.loc);
}

std::optional<std::int32_t> literalInt(const Program& program, ExprId id,
                                       int depth)
{
    if(!id.valid() || depth > 64)
        return std::nullopt;

    const Expr& e = program.exprs[id];
    switch(e.kind)
    {
        case ExprKind::IntLit:
            return e.intValue;

        case ExprKind::Unary:
        {
            auto value = literalInt(program, e.args[0], depth + 1);
            if(!value)
                return std::nullopt;
            if(e.unOp == UnOp::Neg)
                return static_cast<std::int32_t>(
                    -static_cast<std::uint32_t>(*value));
            return static_cast<std::int32_t>(
                ~static_cast<std::uint32_t>(*value));
        }

        default:
            return std::nullopt;
    }
}

Value evalConstExpr(const Program& program, ExprId id, const Scope& scope,
                    int depth)
{
    if(depth > 256)
        evalFail("expression nesting too deep", program.exprs[id].loc);

    const Expr& e = program.exprs[id];
    switch(e.kind)
    {
        case ExprKind::IntLit:
            return Value{e.intValue};

        case ExprKind::StringLit:
            return Value{e.text};

        case ExprKind::Compound:
            evalFail("compound value used as a scalar", e.loc);

        case ExprKind::Binary:
        {
            Value a = evalConstExpr(program, e.args[0], scope, depth + 1);
            Value b = evalConstExpr(program, e.args[1], scope, depth + 1);
            return applyBinary(e.binOp, std::move(a), std::move(b), e.loc);
        }

        case ExprKind::Unary:
            return applyUnary(e.unOp,
                              evalConstExpr(program, e.args[0], scope, depth + 1),
                              e.loc);

        case ExprKind::Identifier:
        {
            // Field-local named values are constants; anything else needs a
            // layout and is rejected here.
            if(e.args.empty() && scope.field.valid())
            {
                const Field& field = program.field(scope.field);
                if(const auto *simple = std::get_if<SimpleField>(&field))
                    for(const auto& named : simple->namedValues)
                        if(named.first == e.text)
                            return evalConstExpr(program, named.second, scope,
                                                 depth + 1);
            }
            evalFail("label \"" + e.text + "\" is not available here", e.loc);
        }

        case ExprKind::CountOf:
            evalFail("unknown array \"" + e.text + "\"", e.loc);

        case ExprKind::ArrayIndex:
        {
            auto it = scope.indices.find(e.text);
            return Value{it == scope.indices.end() ? 0 : it->second};
        }

        case ExprKind::Peek:
            evalFail("peek is not available", e.loc);

        case ExprKind::ReadFile:
        {
            std::string filename = toString(
                evalConstExpr(program, e.args[0], scope, depth + 1), e.loc);
            std::ifstream in(filename, std::ios::binary);
            if(!in)
                evalFail("could not $$read file " + filename, e.loc);
            return Value{std::string(std::istreambuf_iterator<char>(in),
                                     std::istreambuf_iterator<char>())};
        }

        case ExprKind::PackedSize:
            evalFail("$$PackedSize is only supported when decompiling", e.loc);
    }
    evalFail("unsupported expression", e.loc);
}

ExprId resolveNamedValue(const Program& program, const Field* field,
                         ExprId expr, int depth)
{
    if(depth > 64)
        evalFail("recursive named value", program.exprs[expr].loc);

    const Expr& e = program.exprs[expr];
    if(e.kind != ExprKind::Identifier || !e.args.empty())
        return expr;

    if(!field)
        return expr;

    const auto *simple = std::get_if<SimpleField>(field);
    if(!simple)
        return expr;

    for(const auto& named : simple->namedValues)
        if(named.first == e.text)
            return resolveNamedValue(program, field, named.second, depth + 1);
    return expr;
}

// ---------------------------------------------------------------------------
// Lowering: Expr -> Computation
// ---------------------------------------------------------------------------

namespace
{

SymId lowerAddSym(ResourceInstance& inst, Computation comp, yy::location loc)
{
    Sym s;
    s.comp = std::move(comp);
    s.loc = std::move(loc);
    return inst.syms.add(std::move(s));
}

Computation lowerRec(ResourceInstance& inst, ExprId expr, const Scope& scope,
                     int depth);

SymId lowerToSym(ResourceInstance& inst, ExprId expr, const Scope& scope,
                 int depth)
{
    const Expr& e = (*inst.program).exprs[expr];
    return lowerAddSym(inst, lowerRec(inst, expr, scope, depth), e.loc);
}

// Concrete subscript path for an identifier occurrence. Subscript arguments
// must be known before lowering, so only constant expressions are accepted.
std::vector<std::int32_t> subscriptPath(ResourceInstance& inst, const Expr& e,
                                        const Scope& scope)
{
    if(e.args.empty())
        return scope.path;

    const Program& program = *inst.program;
    std::vector<std::int32_t> result;
    result.reserve(e.args.size());
    for(ExprId arg : e.args)
        result.push_back(
            toInt(evalConstExpr(program, arg, scope), program.exprs[arg].loc));
    return result;
}

Computation lowerRec(ResourceInstance& inst, ExprId expr, const Scope& scope,
                     int depth)
{
    const Program& program = *inst.program;
    if(depth > 256)
        evalFail("expression nesting too deep", program.exprs[expr].loc);

    const Expr& e = program.exprs[expr];
    switch(e.kind)
    {
        case ExprKind::IntLit:
            return CConstant{Value{e.intValue}};

        case ExprKind::StringLit:
            return CConstant{Value{e.text}};

        case ExprKind::Compound:
            evalFail("compound value used as a scalar", e.loc);

        case ExprKind::Binary:
            return CBinary{e.binOp, lowerToSym(inst, e.args[0], scope, depth + 1),
                           lowerToSym(inst, e.args[1], scope, depth + 1)};

        case ExprKind::Unary:
            return CUnary{e.unOp, lowerToSym(inst, e.args[0], scope, depth + 1)};

        case ExprKind::Identifier:
        {
            // A field-local named value shadows a label of the same name.
            if(e.args.empty() && scope.field.valid())
            {
                const Field& field = program.field(scope.field);
                if(const auto *simple = std::get_if<SimpleField>(&field))
                    for(const auto& named : simple->namedValues)
                        if(named.first == e.text)
                            return lowerRec(inst, named.second, scope, depth + 1);
            }

            // Exact match, then walk out of enclosing arrays.
            std::vector<std::int32_t> key = subscriptPath(inst, e, scope);
            for(;;)
            {
                auto it = inst.labels.find(std::make_pair(e.text, key));
                if(it != inst.labels.end())
                    return CStart{it->second};

                if(e.args.empty() && !key.empty())
                {
                    key.pop_back();
                    continue;
                }
                break;
            }
            evalFail("label \"" + e.text + "\" is not defined", e.loc);
        }

        case ExprKind::CountOf:
        {
            std::vector<std::int32_t> key = subscriptPath(inst, e, scope);
            for(;;)
            {
                auto it = inst.counts.find(std::make_pair(e.text, key));
                if(it != inst.counts.end())
                    return CConstant{Value{static_cast<std::int32_t>(it->second)}};

                if(key.empty())
                    break;
                key.pop_back();
            }
            evalFail("unknown array \"" + e.text + "\"", e.loc);
        }

        case ExprKind::ArrayIndex:
        {
            auto it = scope.indices.find(e.text);
            return CConstant{Value{it == scope.indices.end() ? 0 : it->second}};
        }

        case ExprKind::Peek:
            return CPeek{lowerToSym(inst, e.args[0], scope, depth + 1),
                         lowerToSym(inst, e.args[1], scope, depth + 1),
                         lowerToSym(inst, e.args[2], scope, depth + 1)};

        case ExprKind::ReadFile:
        {
            std::string filename = toString(
                evalConstExpr(program, e.args[0], scope), e.loc);
            std::ifstream in(filename, std::ios::binary);
            if(!in)
                evalFail("could not $$read file " + filename, e.loc);
            return CConstant{Value{std::string(
                std::istreambuf_iterator<char>(in),
                std::istreambuf_iterator<char>())}};
        }

        case ExprKind::PackedSize:
            evalFail("$$PackedSize is only supported when decompiling", e.loc);
    }
    evalFail("unsupported expression", e.loc);
}

} // namespace

Computation lowerExpr(ResourceInstance& inst, ExprId expr, const Scope& scope)
{
    return lowerRec(inst, expr, scope, 0);
}

void lowerExpressions(ResourceInstance& inst,
                      const std::vector<PendingExpr>& pending)
{
    for(const PendingExpr& p : pending)
    {
        if(!p.target.valid() || !p.expr.valid() || !p.scope.valid())
            continue;
        inst.syms[p.target].comp =
            lowerRec(inst, p.expr, inst.scopes[p.scope], 0);
    }
}

std::optional<unsigned> staticWidth(SimpleType type)
{
    switch(type)
    {
        case SimpleType::Boolean: return 1;
        case SimpleType::Byte:    return 8;
        case SimpleType::Char:    return 8;
        case SimpleType::Integer: return 16;
        case SimpleType::LongInt: return 32;
        default:
            return std::nullopt;
    }
}

std::optional<unsigned> fieldWidth(const Program& program,
                                   const SimpleField& field)
{
    return fieldWidth(program, field, Scope{});
}

std::optional<unsigned> fieldWidth(const Program& program,
                                   const SimpleField& field,
                                   const Scope& scope,
                                   EvalServices* services)
{
    if(auto width = staticWidth(field.type))
        return width;

    if(field.type != SimpleType::BitString || !field.width.valid())
        return std::nullopt;

    EvalServices empty;
    ExprEvaluator evaluator(program, services ? *services : empty);

    try
    {
        Value width = evaluator.eval(field.width, scope, 0);
        if(!isInt(width))
            return std::nullopt;

        // The expression core represents values as 32-bit integers.
        std::int32_t bits = asInt(width);
        if(bits < 0 || bits > 32)
            return std::nullopt;
        return static_cast<unsigned>(bits);
    }
    catch(const EvalError&)
    {
        return std::nullopt;
    }
}
