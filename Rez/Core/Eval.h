#ifndef REZ_CORE_EVAL_H
#define REZ_CORE_EVAL_H

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "Core/Model.h"

// An expression could not be determined from the current bindings. Callers
// choose the policy: Rez treats it as an error, DeRez uses it to try another
// decode path or fall back to data.
class UnknownValue : public EvalError
{
public:
    using EvalError::EvalError;
};

// External bindings used by the expression evaluator. Field-local named
// values and array indices are read directly from Program and Scope; these
// providers supply everything else.
//
// The defaults describe constant-only evaluation: no labels, no counts, and
// no bit source. Concrete evaluators override the providers they can answer.
class EvalServices
{
public:
    virtual ~EvalServices() = default;

    // Exact lookup; the evaluator handles walking out of enclosing arrays.
    virtual std::optional<std::int32_t> label(
        const std::string&, const std::vector<std::int32_t>&)
    {
        return std::nullopt;
    }

    virtual std::optional<std::int32_t> count(
        const std::string&, const std::vector<std::int32_t>&)
    {
        return std::nullopt;
    }

    // Read width bits at an absolute bit position.
    virtual std::int32_t peek(std::int64_t, std::int32_t,
                              const yy::location& loc)
    {
        throw EvalError("peek is not available", loc);
    }
};

class ExprEvaluator
{
public:
    ExprEvaluator(const Program& program, EvalServices& services)
        : program(program), services(services)
    {}

    Value eval(ExprId id, const Scope& scope, int depth = 0) const;

private:
    Value evalIdentifier(const Expr& e, const Scope& scope, int depth) const;
    Value evalCountOf(const Expr& e, const Scope& scope, int depth) const;
    std::vector<std::int32_t> subscripts(const Expr& e, const Scope& scope,
                                         int depth) const;

    const Program& program;
    EvalServices& services;
};

std::int32_t toInt(const Value& v, yy::location loc);
const std::string& toString(const Value& v, yy::location loc);

Value applyBinary(BinOp op, Value a, Value b, yy::location loc);
Value applyUnary(UnOp op, Value a, yy::location loc);

// Constant folding with no bindings.
std::optional<std::int32_t> literalInt(const Program& program, ExprId id,
                                       int depth = 0);

// Evaluate an expression that must not depend on layout state: literals,
// arithmetic, array indices from the scope, and $$read. Labels, $$CountOf,
// and peeks are rejected with EvalError because no layout exists here.
Value evalConstExpr(const Program& program, ExprId id, const Scope& scope,
                    int depth = 0);

// Resolve an identifier through a field's named values without evaluating it.
ExprId resolveNamedValue(const Program& program, const Field* field,
                         ExprId expr, int depth = 0);

// An expression that must be lowered into the symbol graph after the
// structure pass has registered every label and count. The target symbol
// already exists; lowering fills in its computation.
struct PendingExpr
{
    SymId target = noSym;
    ExprId expr = noExpr;
    ScopeId scope = noScope;
};

// Lower one expression into a Computation. Child expressions get symbols of
// their own; the returned Computation belongs to a symbol the caller owns.
// Labels resolve to their node's start, counts to their recorded value.
Computation lowerExpr(ResourceInstance& inst, ExprId expr, const Scope& scope);

// Fill every pending target symbol with the lowered form of its expression.
void lowerExpressions(ResourceInstance& inst,
                      const std::vector<PendingExpr>& pending);

// Width of a fixed-width simple type; nullopt for variable-width types.
std::optional<unsigned> staticWidth(SimpleType type);
std::optional<unsigned> fieldWidth(const Program& program,
                                   const SimpleField& field);
std::optional<unsigned> fieldWidth(const Program& program,
                                   const SimpleField& field,
                                   const Scope& scope,
                                   EvalServices* services = nullptr);

#endif // REZ_CORE_EVAL_H
