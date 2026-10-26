#ifndef REZ_CORE_VALUE_H
#define REZ_CORE_VALUE_H

#include <cstdint>
#include <stdexcept>
#include <string>
#include <variant>
#include <vector>

#include "location.hh"

#include "Id.h"

struct ExprTag;
struct SymTag;
struct NodeTag;
struct FieldTag;
struct DataTag;
struct ScopeTag;
struct EquationTag;
struct IncidenceTag;

using ExprId = Id<ExprTag>;
using SymId = Id<SymTag>;
using NodeId = Id<NodeTag>;
using FieldId = Id<FieldTag>;
using DataId = Id<DataTag>;
using ScopeId = Id<ScopeTag>;
using EquationId = Id<EquationTag>;
using IncidenceId = Id<IncidenceTag>;

inline constexpr ExprId noExpr{};
inline constexpr SymId noSym{};
inline constexpr NodeId noNode{};
inline constexpr FieldId noField{};
inline constexpr DataId noData{};
inline constexpr ScopeId noScope{};
inline constexpr EquationId noEquation{};
inline constexpr IncidenceId noIncidence{};

// A switch case that has not been selected.
inline constexpr std::uint32_t noCase = 0xFFFFFFFFu;

// An integer (32-bit, as in Rez) or a byte string.
using Value = std::variant<std::int32_t, std::string>;

inline bool isInt(const Value& v) { return std::holds_alternative<std::int32_t>(v); }
inline bool isString(const Value& v) { return std::holds_alternative<std::string>(v); }

inline std::int32_t asInt(const Value& v)
{
    if(!isInt(v))
        throw std::logic_error("value is not an integer");
    return std::get<std::int32_t>(v);
}

inline const std::string& asString(const Value& v)
{
    if(!isString(v))
        throw std::logic_error("value is not a string");
    return std::get<std::string>(v);
}

// A failure while evaluating a symbolic value. Carries the source location of
// the operation that failed, not necessarily the location of the original bad
// input, so callers add context as the exception propagates.
class EvalError : public std::runtime_error
{
public:
    EvalError(std::string message, yy::location loc)
        : std::runtime_error(std::move(message)), location(std::move(loc))
    {}

    yy::location location;
};

enum class BinOp
{
    Xor, Or, And, Shl, Shr,
    Eq, Ne, Lt, Le, Gt, Ge,
    Add, Sub, Mul, Div, Mod, Concat
};

enum class UnOp
{
    Neg, Complement
};

enum class ExprKind
{
    IntLit,
    StringLit,
    Compound,                  // only as a data value (point/rect)
    Binary,
    Unary,
    Identifier,
    CountOf,
    ArrayIndex,
    Peek,
    ReadFile,
    PackedSize
};

struct Expr
{
    ExprKind kind = ExprKind::IntLit;
    yy::location loc;
    std::vector<ExprId> args;
    std::int32_t intValue = 0;
    std::string text;

    // Only meaningful for Binary/Unary.
    BinOp binOp = BinOp::Add;
    UnOp unOp = UnOp::Neg;
};

using ExprArena = Arena<ExprTag, Expr>;

#endif // REZ_CORE_VALUE_H
