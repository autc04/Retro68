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

// A range into Program::fieldChildren. A range is not an ID, and it cannot be
// indexed without the owning Program.
struct FieldRange
{
    std::uint32_t first = 0;
    std::uint32_t count = 0;

    bool empty() const { return count == 0; }
};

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
    FieldRange fields;                // element schema
    yy::location loc;
};

struct SwitchCase
{
    std::string name;
    FieldRange fields;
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
    Evaluating,
    Known,
    Failed
};

struct CConstant
{
    Value value;
};

struct CBinary
{
    BinOp op = BinOp::Add;
    SymId a = noSym;
    SymId b = noSym;
};

struct CUnary
{
    UnOp op = UnOp::Neg;
    SymId a = noSym;
};

// start(node) = start(parent) + sum of sizes of preceding siblings.
struct CStart
{
    NodeId node = noNode;
};

// end(node) = end(parent) - sum of sizes of following siblings.
// DeRez only: Rez has no RootEnd anchor.
struct CEnd
{
    NodeId node = noNode;
};

// start(node) = end(node) - size(node), for back-anchored fixed-size nodes.
struct CStartFromEnd
{
    NodeId node = noNode;
};

// Position of a zero-size marker: start when available, otherwise end.
struct CPosition
{
    NodeId node = noNode;
};

// Size of an unresolved hole. Always unknown; the hole is removed when its
// elements or branch are instantiated.
struct CHoleSize {};

// peek(address, offset, width)
struct CPeek
{
    SymId address = noSym;
    SymId offset = noSym;
    SymId width = noSym;
};

// Sum of the sizes of a node's children.
struct CSum
{
    NodeId node = noNode;
};

struct CFillSize
{
    int unitBits = 8;
    SymId count = noSym;
};

struct CAlignSize
{
    NodeId node = noNode;
    int boundaryBits = 8;
};

struct CStringSize
{
    NodeId node = noNode;
};

// Declared string width, or -1 when the width is self-referential and the
// content length is used instead. The value is memoized, so the fallback
// decision is taken once per field occurrence.
struct CDeclaredWidth
{
    SymId width = noSym;
};

using Computation = std::variant<CConstant, CBinary, CUnary,
                                 CStart, CEnd, CStartFromEnd, CPosition,
                                 CPeek, CSum,
                                 CFillSize, CAlignSize, CStringSize,
                                 CDeclaredWidth, CHoleSize>;

struct Sym
{
    SymState state = SymState::Unknown;
    Value value;
    Computation comp;
    yy::location loc;
};

using SymArena = Arena<SymTag, Sym>;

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

    // Children are IDs stored contiguously in ResourceInstance::childIds.
    std::uint32_t childFirst = 0;
    std::uint32_t childCount = 0;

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
    FieldRange fields;
};

// Everything produced by parsing: type definitions and the AST for schema and
// resource-body expressions. Shared by every ResourceInstance.
struct Program
{
    ExprArena exprs;
    FieldArena fields;
    std::vector<FieldId> fieldChildren;
    DataArena data;
    std::map<TypeSpec, TypeDefinition> types;

    FieldId fieldAt(FieldRange range, std::uint32_t i) const
    {
        assert(range.first + i < fieldChildren.size());
        return fieldChildren[range.first + i];
    }

    const Field& field(FieldId id) const { return fields[id]; }
};

struct ResourceInstance
{
    const Program* program = nullptr;
    DataId body = noData;

    SymArena syms;
    ScopeArena scopes;
    NodeArena nodes;
    std::vector<NodeId> childIds;

    NodeId root = noNode;
    SymId rootSize = noSym;
    SymId rootEnd = noSym;   // RootEnd anchor; set by the DeRez driver only

    std::map<std::pair<std::string, std::vector<std::int32_t>>, NodeId> labels;
    std::map<std::pair<std::string, std::vector<std::int32_t>>, std::uint32_t> counts;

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
    FieldId fieldAt(FieldRange range, std::uint32_t i) const
    {
        return program->fieldAt(range, i);
    }

    NodeId child(NodeId parent, std::uint32_t i) const
    {
        const Node& p = nodes[parent];
        return childIds[p.childFirst + i];
    }

    std::uint32_t childCount(NodeId parent) const
    {
        return nodes[parent].childCount;
    }
};

#endif // REZ_CORE_MODEL_H
