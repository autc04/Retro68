#ifndef REZ_CORE_MODEL_H
#define REZ_CORE_MODEL_H

#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

#include "TypeSpec.h"
#include "Value.h"

// ---------------------------------------------------------------------------
// Schema AST
// ---------------------------------------------------------------------------

enum class SimpleType
{
    Boolean,
    Byte,
    Integer,
    LongInt,
    Rect,
    Point,
    Char,
    PString,
    WString,
    String,
    BitString,
    CString
};

constexpr std::uint8_t AttrHex      = 1u << 0;
constexpr std::uint8_t AttrKey      = 1u << 1;
constexpr std::uint8_t AttrUnsigned = 1u << 2;
constexpr std::uint8_t AttrLiteral  = 1u << 3;
constexpr std::uint8_t AttrBinary   = 1u << 4;

inline bool isStringType(SimpleType type)
{
    return type == SimpleType::Char || type == SimpleType::String
           || type == SimpleType::PString || type == SimpleType::WString
           || type == SimpleType::CString;
}

struct SimpleField
{
    SimpleType type = SimpleType::Integer;
    std::uint8_t attrs = 0;
    ExprId width = noExpr;            // bitstring width / string length
    ExprId value = noExpr;            // `= expr`, no input is consumed
    std::vector<std::pair<std::string, ExprId>> namedValues;
    ExprId lastNamedValue = noExpr;   // parser helper for implicit enums
    yy::location loc;
};

enum class FillUnit
{
    Bit = 1,
    Nibble = 4,
    Byte = 8,
    Word = 16,
    Long = 32
};

struct ArrayField
{
    std::string name;                 // empty if anonymous
    ExprId count = noExpr;            // consistency constraint
    bool wide = false;
    IdList<FieldTag> fields;          // element schema
    yy::location loc;
};

struct SwitchCase
{
    std::string name;
    IdList<FieldTag> fields;
    yy::location loc;
};

struct SwitchField
{
    std::vector<SwitchCase> cases;
    yy::location loc;
};

struct LabelField
{
    std::string name;
    yy::location loc;
};

struct FillField
{
    FillUnit unit = FillUnit::Bit;
    ExprId count = noExpr;            // noExpr means one unit
    bool align = false;
    yy::location loc;
};

using Field = std::variant<SimpleField, ArrayField, SwitchField,
                           LabelField, FillField>;

using FieldArena = Arena<FieldTag, Field>;

// ---------------------------------------------------------------------------
// Data tree (resource body)
// ---------------------------------------------------------------------------

enum class DataItemKind
{
    Expr,
    Compound,
    Case
};

struct DataItem
{
    DataItemKind kind = DataItemKind::Expr;
    ExprId expr = noExpr;
    DataId compound = noData;
    std::string tag;                  // for Case
    DataId caseBody = noData;         // for Case
    yy::location loc;
};

enum class DataTokenKind
{
    Item,
    Comma,
    Semicolon
};

struct DataToken
{
    DataTokenKind kind = DataTokenKind::Item;
    DataItem item;
};

struct DataCompound
{
    std::vector<DataToken> tokens;
};

using DataArena = Arena<DataTag, DataCompound>;

// ---------------------------------------------------------------------------
// Symbols
// ---------------------------------------------------------------------------

enum class SymState
{
    Unknown,
    Known
};

struct CConstant
{
    Value value;
};

struct CBinary
{
    BinOp op = BinOp::Add;
};

struct CUnary
{
    UnOp op = UnOp::Neg;
};

// out = read bits at address + offset.
struct CPeek {};

struct CFillSize
{
    int unitBits = 8;
};

struct CAlignSize
{
    int boundaryBits = 8;
};

// out = size of the string content after the type's cap, plus the type's
// prefix. Operands are [out, value]; used when the field has no declared width.
struct CStringSize
{
    SimpleType type;
};

// out = declared width in bits, capped per type and including the prefix.
// Operands are [out, declared]. The content is deliberately not an operand:
// the declared size does not depend on it.
struct CDeclaredStringSize
{
    SimpleType type;
};

// Relates a numeric field's stored bit pattern to its value.
//
// operands: [stored, value, width]
//
// `stored` is the canonical stored pattern as a signed 32-bit value (what a
// peek returns); `value` is the field's value as the schema denotes it. The
// relation is `stored = signExtend(value & mask(width), width)`; the reverse
// direction honours `unsigned`, which only affects the value's display form.
//
// Folding rejects a value outside -(2^(width-1)) .. 2^width-1, matching Rez's
// write check. When both sides are known the folded value must match `stored`,
// so both spellings of a bit pattern (e.g. -1 and 255 for a byte) are accepted.
struct CFieldValue
{
    bool isUnsigned = false;
};

// out = declared width, validated to be non-negative. The width expression is
// the operand; emission uses the result to normalize the content.
struct CDeclaredWidth {};

using EquationData = std::variant<CConstant, CBinary, CUnary, CPeek,
                                  CFillSize, CAlignSize, CStringSize,
                                  CDeclaredStringSize, CFieldValue,
                                  CDeclaredWidth>;

// A relation over syms. operands[0] is the conventional output; nothing in the
// data structure enforces that, and a future equation may be solved for any
// operand. Equations are immutable after creation.
struct Equation
{
    IdList<SymTag> operands;
    EquationData data;
    yy::location loc;
};

// One entry in a sym's incidence list: an equation that mentions this sym.
struct Incidence
{
    EquationId equation = noEquation;
    IncidenceId next = noIncidence;
};

// A value cell. It is not a computation: the equations live in their own arena.
struct Sym
{
    SymState state = SymState::Unknown;
    Value value;
    IncidenceId incidences = noIncidence;
    yy::location loc;
};

using SymArena = Arena<SymTag, Sym>;
using EquationArena = Arena<EquationTag, Equation>;
using IncidenceArena = Arena<IncidenceTag, Incidence>;

struct Scope
{
    FieldId field = noField;          // for named values
    std::vector<std::int32_t> path;    // current array subscripts (1-based)
    std::map<std::string, std::int32_t> indices; // array name -> index
};

using ScopeArena = Arena<ScopeTag, Scope>;

// ---------------------------------------------------------------------------
// Layout tree
// ---------------------------------------------------------------------------

enum class NodeKind
{
    Sequence,
    IntField,
    StringField,
    Label,
    Fill,
    Align,
    ArrayElementsHole,
    SwitchHole
};

struct SequenceData {};
struct LabelData {};

struct IntFieldData
{
    SimpleType type;
    std::uint8_t attrs = 0;
    SymId width = noSym;
    SymId value = noSym;
};

struct StringFieldData
{
    SimpleType type;
    std::uint8_t attrs = 0;
    SymId value = noSym;
    SymId declared = noSym;   // CDeclaredWidth, or a constant for char
};

struct FillData
{
    FillUnit unit;
    SymId count;
};

struct AlignData
{
    FillUnit unit;
};

// DeRez-only. Stands for the still-unresolved elements of an array.
struct ArrayElementsHoleData
{
    FieldId array = noField;   // the ArrayField in Program
};

// DeRez-only. Stands for an unresolved switch branch.
struct SwitchHoleData
{
    FieldId sw = noField;      // the SwitchField in Program
};

using NodePayload = std::variant<SequenceData, LabelData, IntFieldData,
                                 StringFieldData, FillData, AlignData,
                                 ArrayElementsHoleData, SwitchHoleData>;

struct Node
{
    Node() = delete;
    explicit Node(NodePayload payload) : payload(std::move(payload)) {}

    SymId size = noSym;               // the only independent layout quantity
    SymId start = noSym;              // memoized derived start position
    SymId end = noSym;                // memoized derived end position (DeRez)

    NodeId parent = noNode;           // noNode for the root

    // This node's run in ResourceInstance::childIds.
    IdList<NodeTag> children;

    yy::location loc;
    NodePayload payload;
};

inline NodeKind nodeKind(const Node& node)
{
    return std::visit(
        [](const auto& data) -> NodeKind
        {
            using T = std::decay_t<decltype(data)>;
            if constexpr(std::is_same_v<T, SequenceData>)
                return NodeKind::Sequence;
            else if constexpr(std::is_same_v<T, LabelData>)
                return NodeKind::Label;
            else if constexpr(std::is_same_v<T, IntFieldData>)
                return NodeKind::IntField;
            else if constexpr(std::is_same_v<T, StringFieldData>)
                return NodeKind::StringField;
            else if constexpr(std::is_same_v<T, FillData>)
                return NodeKind::Fill;
            else if constexpr(std::is_same_v<T, AlignData>)
                return NodeKind::Align;
            else if constexpr(std::is_same_v<T, ArrayElementsHoleData>)
                return NodeKind::ArrayElementsHole;
            else if constexpr(std::is_same_v<T, SwitchHoleData>)
                return NodeKind::SwitchHole;
            else
                static_assert(sizeof(T) == 0, "unhandled node payload");
        },
        node.payload);
}

using NodeArena = Arena<NodeTag, Node>;

// A syntactic identifier with optional subscript expressions. Used by the
// parser for labels, named values and the argument of $$CountOf/$$ArrayIndex.
struct IdentifierRef
{
    std::string name;
    std::vector<ExprId> args;
    yy::location loc;
};
using NodeArena = Arena<NodeTag, Node>;

struct TypeDefinition
{
    IdList<FieldTag> fields;
};

// Everything produced by parsing: type definitions and the AST for schema and
// resource-body expressions. Shared by every ResourceInstance.
struct Program
{
    ExprArena exprs;
    FieldArena fields;
    IdArena<FieldTag> fieldChildren;  // one run per field list
    DataArena data;
    std::map<TypeSpec, TypeDefinition> types;

    FieldId fieldAt(IdList<FieldTag> range, std::uint32_t i) const
    {
        assert(i < range.count);
        return fieldChildren[range[i]];
    }

    const Field& field(FieldId id) const { return fields[id]; }
};

using LabelKey = std::pair<std::string, std::vector<std::int32_t>>;

struct ResourceInstance
{
    const Program* program = nullptr;
    DataId body = noData;

    SymArena syms;
    EquationArena equations;
    IncidenceArena incidences;
    IdArena<SymTag> operands;         // equation operand lists

    ScopeArena scopes;
    NodeArena nodes;
    IdArena<NodeTag> childIds;        // one run per parent

    NodeId root = noNode;
    SymId rootSize = noSym;
    SymId rootEnd = noSym;   // RootEnd anchor; set by the DeRez driver only

    std::map<LabelKey, NodeId> labels;
    std::map<LabelKey, std::uint32_t> counts;

    struct ArrayConstraint
    {
        SymId declared = noSym;
        std::uint32_t actual = 0;
        yy::location loc;
    };
    std::vector<ArrayConstraint> arrayConstraints;

    std::size_t maxBits = std::size_t(16) * 1024 * 1024 * 8;

    // Helpers
    const Expr& expr(ExprId id) const { return program->exprs[id]; }
    const Field& field(FieldId id) const { return program->fields[id]; }
    const DataCompound& data(DataId id) const { return program->data[id]; }
    FieldId fieldAt(IdList<FieldTag> range, std::uint32_t i) const
    {
        return program->fieldAt(range, i);
    }

    NodeId child(NodeId parent, std::uint32_t i) const
    {
        return childIds[nodes[parent].children[i]];
    }

    std::uint32_t childCount(NodeId parent) const
    {
        return nodes[parent].children.count;
    }
};

#endif // REZ_CORE_MODEL_H
