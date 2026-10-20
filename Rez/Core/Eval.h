#ifndef REZ_CORE_EVAL_H
#define REZ_CORE_EVAL_H

#include <cstdint>
#include <functional>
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
struct EvalServices
{
    using BindingLookup = std::function<std::optional<std::int32_t>(
        const std::string&, const std::vector<std::int32_t>&)>;

    // Exact lookup; the evaluator handles walking out of enclosing arrays.
    BindingLookup label;
    BindingLookup count;

    // Read width bits at an absolute bit position.
    std::function<std::int32_t(std::int64_t position, std::int32_t width,
                               const yy::location&)> peek;
};

class ExprEvaluator
{
public:
    ExprEvaluator(const Program& program, const EvalServices& services)
        : program(program), services(services)
    {}

    Value eval(ExprId id, const Scope& scope, int depth = 0) const;

private:
    Value evalIdentifier(const Expr& e, const Scope& scope, int depth) const;
    Value evalCountOf(const Expr& e, const Scope& scope, int depth) const;
    std::vector<std::int32_t> subscripts(const Expr& e, const Scope& scope,
                                         int depth) const;

    const Program& program;
    const EvalServices& services;
};

std::int32_t toInt(const Value& v, yy::location loc);
const std::string& toString(const Value& v, yy::location loc);

Value applyBinary(BinOp op, Value a, Value b, yy::location loc);
Value applyUnary(UnOp op, Value a, yy::location loc);

// Constant folding with no bindings.
std::optional<std::int32_t> literalInt(const Program& program, ExprId id,
                                       int depth = 0);

// Resolve an identifier through a field's named values without evaluating it.
ExprId resolveNamedValue(const Program& program, const Field* field,
                         ExprId expr, int depth = 0);

// Width of a fixed-width simple type; nullopt for variable-width types.
std::optional<unsigned> staticWidth(SimpleType type);
std::optional<unsigned> fieldWidth(const Program& program,
                                   const SimpleField& field);
std::optional<unsigned> fieldWidth(const Program& program,
                                   const SimpleField& field,
                                   const Scope& scope,
                                   const EvalServices* services = nullptr);

#endif // REZ_CORE_EVAL_H
