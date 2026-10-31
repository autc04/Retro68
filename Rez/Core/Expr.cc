#include "Core/Expr.h"

#include "Core/GraphBuild.h"
#include "Core/Journal.h"

#include <fstream>
#include <iterator>
#include <limits>
#include <span>
#include <utility>
#include <vector>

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

std::int32_t signExtend(std::uint64_t value, unsigned width)
{
    if(width == 0)
        return 0;
    if(width >= 32)
        return static_cast<std::int32_t>(value);

    std::uint32_t mask = (std::uint32_t{1} << width) - 1;
    std::uint32_t result = static_cast<std::uint32_t>(value) & mask;
    if(result & (std::uint32_t{1} << (width - 1)))
        result |= ~mask;
    return static_cast<std::int32_t>(result);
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
            // Apple Rez treats out-of-range counts as a zero result.
            if(y < 0 || y >= 32)
                return Value{0};
            return Value{static_cast<std::int32_t>(ux << y)};
        case BinOp::Shr:
            // `>>` is arithmetic: the sign fills, including for counts >= 32.
            if(y < 0 || y >= 32)
                return Value{x < 0 ? -1 : 0};
            if(y == 0)
                return Value{x};
            {
                std::uint32_t shifted = ux >> y;
                if(x < 0)
                    shifted |= ~std::uint32_t{0} << (32 - y);
                return Value{static_cast<std::int32_t>(shifted)};
            }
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
            // Apple Rez returns INT_MIN for the one overflowing signed
            // quotient. Computing it directly would be undefined behavior.
            if(x == std::numeric_limits<std::int32_t>::min() && y == -1)
                return Value{std::numeric_limits<std::int32_t>::min()};
            return Value{static_cast<std::int32_t>(x / y)};
        case BinOp::Mod:
            if(y == 0)
                evalFail("division by zero", loc);
            // The corresponding remainder is mathematical zero; evaluating
            // INT_MIN % -1 directly would be undefined behavior.
            if(x == std::numeric_limits<std::int32_t>::min() && y == -1)
                return Value{0};
            return Value{static_cast<std::int32_t>(x % y)};
        case BinOp::Concat:
            break;
    }
    evalFail("invalid binary operation", loc);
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
                        if(nameEqual(named.first, e.text))
                            return evalConstExpr(program, named.second, scope,
                                                 depth + 1);
            }
            evalFail("label \"" + e.text + "\" is not available here", e.loc);
        }

        case ExprKind::CountOf:
            evalFail("$$CountOf is not available here", e.loc);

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
        if(nameEqual(named.first, e.text))
            return resolveNamedValue(program, field, named.second, depth + 1);
    return expr;
}

// ---------------------------------------------------------------------------
// Lowering: Expr -> equations
// ---------------------------------------------------------------------------

namespace
{

// Attach an equation to the caller's symbol, or to a fresh symbol when the
// caller does not own the output (a subexpression).
SymId emitEquation(Journal& journal, SymId target, EquationData data,
                   std::vector<SymId> operands, yy::location loc)
{
    if(target.valid())
    {
        addEquationTo(journal, target, std::move(data), std::move(operands),
                      std::move(loc));
        return target;
    }
    return addEquationSym(journal, std::move(data), std::move(operands),
                          std::move(loc));
}

SymId lowerRec(ResourceInstance& inst, Journal& journal, ExprId expr,
               const Scope& scope, int depth, SymId target);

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

SymId lowerRec(ResourceInstance& inst, Journal& journal, ExprId expr,
               const Scope& scope, int depth, SymId target)
{
    const Program& program = *inst.program;
    if(depth > 256)
        evalFail("expression nesting too deep", program.exprs[expr].loc);

    const Expr& e = program.exprs[expr];
    switch(e.kind)
    {
        case ExprKind::IntLit:
            return emitEquation(journal, target,
                                CConstant{Value{e.intValue}}, {}, e.loc);

        case ExprKind::StringLit:
            return emitEquation(journal, target, CConstant{Value{e.text}},
                                {}, e.loc);

        case ExprKind::Compound:
            evalFail("compound value used as a scalar", e.loc);

        case ExprKind::Binary:
        {
            SymId a = lowerRec(inst, journal, e.args[0], scope, depth + 1,
                               noSym);
            SymId b = lowerRec(inst, journal, e.args[1], scope, depth + 1,
                               noSym);
            return emitEquation(journal, target, CBinary{e.binOp},
                                {a, b}, e.loc);
        }

        case ExprKind::Unary:
        {
            SymId a = lowerRec(inst, journal, e.args[0], scope, depth + 1,
                               noSym);
            return emitEquation(journal, target, CUnary{e.unOp}, {a},
                                e.loc);
        }

        case ExprKind::Identifier:
        {
            // A field-local named value shadows a label of the same name.
            if(e.args.empty() && scope.field.valid())
            {
                const Field& field = program.field(scope.field);
                if(const auto *simple = std::get_if<SimpleField>(&field))
                    for(const auto& named : simple->namedValues)
                        if(nameEqual(named.first, e.text))
                            return lowerRec(inst, journal, named.second, scope,
                                            depth + 1, target);
            }

            // Exact match, then walk out of enclosing arrays.
            std::vector<std::int32_t> key = subscriptPath(inst, e, scope);
            for(;;)
            {
                auto it = inst.labels.find(std::make_pair(e.text, key));
                if(it != inst.labels.end())
                {
                    // A label is a boundary; a reference copies its start.
                    SymId zero =
                        addConstantSym(journal, Value{std::int32_t{0}}, e.loc);
                    return emitEquation(journal, target, CBinary{BinOp::Add},
                                        {inst.nodes[it->second].start, zero},
                                        e.loc);
                }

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
                {
                    // A count is a symbol that the array may not have decided
                    // yet, so the reference copies it the way a label
                    // reference does.
                    SymId zero =
                        addConstantSym(journal, Value{std::int32_t{0}}, e.loc);
                    return emitEquation(journal, target, CBinary{BinOp::Add},
                                        {it->second, zero}, e.loc);
                }

                if(key.empty())
                    break;
                key.pop_back();
            }
            evalFail("unknown array \"" + e.text + "\"", e.loc);
        }

        case ExprKind::ArrayIndex:
        {
            auto it = scope.indices.find(e.text);
            return emitEquation(
                journal, target,
                CConstant{Value{it == scope.indices.end() ? 0 : it->second}},
                {}, e.loc);
        }

        case ExprKind::Peek:
        {
            SymId address = lowerRec(inst, journal, e.args[0], scope,
                                     depth + 1, noSym);
            SymId offset = lowerRec(inst, journal, e.args[1], scope,
                                    depth + 1, noSym);
            SymId width = lowerRec(inst, journal, e.args[2], scope,
                                   depth + 1, noSym);
            return emitEquation(journal, target, CPeek{},
                                {address, offset, width}, e.loc);
        }

        case ExprKind::ReadFile:
        {
            std::string filename = toString(
                evalConstExpr(program, e.args[0], scope), e.loc);
            std::ifstream in(filename, std::ios::binary);
            if(!in)
                evalFail("could not $$read file " + filename, e.loc);
            return emitEquation(
                journal, target,
                CConstant{Value{std::string(
                    std::istreambuf_iterator<char>(in),
                    std::istreambuf_iterator<char>())}},
                {}, e.loc);
        }

        case ExprKind::PackedSize:
            evalFail("$$PackedSize is only supported when decompiling", e.loc);
    }
    evalFail("unsupported expression", e.loc);
}

} // namespace

SymId lowerExpr(ResourceInstance& inst, Journal& journal, ExprId expr,
                const Scope& scope)
{
    return lowerRec(inst, journal, expr, scope, 0, noSym);
}

void lowerExpressions(ResourceInstance& inst, Journal& journal,
                      const std::vector<PendingExpr>& pending)
{
    for(const PendingExpr& p : pending)
    {
        if(!p.target.valid() || !p.expr.valid() || !p.scope.valid())
            continue;
        lowerRec(inst, journal, p.expr, inst.scopes[p.scope], 0, p.target);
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
                                   const Scope& scope)
{
    if(auto width = staticWidth(field.type))
        return width;

    if(field.type != SimpleType::BitString || !field.width.valid())
        return std::nullopt;

    try
    {
        Value width = evalConstExpr(program, field.width, scope);
        if(!isInt(width))
            return std::nullopt;

        // The expression core represents values as 32-bit integers.
        std::int32_t bits = asInt(width);
        if(bits < 1 || bits > 32)
            return std::nullopt;
        return static_cast<unsigned>(bits);
    }
    catch(const EvalError&)
    {
        return std::nullopt;
    }
}
