#ifndef REZ_CORE_EXPR_H
#define REZ_CORE_EXPR_H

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

class Journal;

// Lower one expression into a Computation. Child expressions get symbols of
// their own; the returned Computation belongs to a symbol the caller owns.
// Labels resolve to their node's position, counts to their recorded value.
Computation lowerExpr(ResourceInstance& inst, Journal& journal, ExprId expr,
                      const Scope& scope);

// Fill every pending target symbol with the lowered form of its expression.
void lowerExpressions(ResourceInstance& inst, Journal& journal,
                      const std::vector<PendingExpr>& pending);

// Width of a fixed-width simple type; nullopt for variable-width types.
std::optional<unsigned> staticWidth(SimpleType type);
std::optional<unsigned> fieldWidth(const Program& program,
                                   const SimpleField& field);
std::optional<unsigned> fieldWidth(const Program& program,
                                   const SimpleField& field,
                                   const Scope& scope);

#endif // REZ_CORE_EXPR_H
