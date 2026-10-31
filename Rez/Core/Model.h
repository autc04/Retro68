#ifndef REZ_CORE_MODEL_H
#define REZ_CORE_MODEL_H

#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "Name.h"
#include "Overloads.h"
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

// A literal value from the payload.
//
// operands: [out]
// out == payload.value
struct CConstant
{
    Value value;
};

// A binary arithmetic or comparison operation.
//
// operands: [out, a, b]
// out == a op b
//
// Add and Sub also derive `a` or `b` from the other two. Mul derives a factor
// while it is still unknown, when the product is an exact multiple of the
// other one; that reverse direction assumes the product did not overflow and
// is never used to check a known factor. The remaining operators are computed
// forward and checked.
struct CBinary
{
    BinOp op = BinOp::Add;
};

// A unary operation.
//
// operands: [out, a]
// out == op a
//
// Neg and Complement are involutions, so `a` also follows from `out`.
struct CUnary
{
    UnOp op = UnOp::Neg;
};

// Reads bits from the resource.
//
// operands: [out, address, offset, width]
// out == signExtend(peek(address + offset, width), width)
//
// The separate address and offset operands mirror the source-level
// `$$BitField(label, startingPosition, numberOfBits)`, which takes the label
// and the starting position as two arguments; `$$Word`/`$$Byte`/`$$Long`
// desugar to it with a zero starting position. Evaluation only sums the two,
// so the split exists to lower the source arguments one-to-one, not because
// they mean different things to a bit source.
struct CPeek {};

// The size of a fill run, in bits.
//
// operands: [out, count]
// out == count * unitBits, count >= 0
struct CFillSize
{
    int unitBits = 8;
};

// The padding needed to reach an alignment boundary.
//
// operands: [out, start]
// out == (boundaryBits - start % boundaryBits) % boundaryBits
struct CAlignSize
{
    int boundaryBits = 8;
};

// The size of a string without a declared length, derived from its content.
//
// operands: [out, content]
// out == 8 * len(normalize(type, content)) + prefixBits(type)
//
// `normalize` applies the type's cap and terminator rules: pstring and wstring
// cap the content, and cstring gains a terminator if it lacks one.
struct CStringSize
{
    SimpleType type;
};

// The size of a pstring/wstring whose width is not declared: the prefix read
// from the field's start, plus the prefix's own bytes.
//
// operands: [out, start]
// out == (prefix + prefixBytes(type)) * 8, prefix = peek(start, prefixBits(type))
//
// DeRez only: in Rez the size comes from the content.
struct CPrefixedStringSize
{
    SimpleType type;
};

// The size of an undeclared cstring from its terminator: the bytes from the
// field's start are scanned for the first NUL.
//
// operands: [out, start]
// out == 8 * (index of the first NUL byte - start / 8 + 1)
//
// `limitBits` bounds the scan: the end of the resource. The field's own end is
// not usable, since finding it is what this equation is for. A later field's
// NUL cannot be mistaken for the terminator earlier than the terminator itself,
// and the structural equations reject a size that does not fit the layout.
//
// Throws when the start is not byte-aligned or no NUL precedes the limit.
// DeRez only: Rez knows the content and sizes the field from it.
struct CScannedStringSize
{
    std::int32_t limitBits;
};

// The size of a string from its declared length.
//
// operands: [out, declared]
// out == (declared + prefixBytes(type)) * 8
//
// `declared` is validated against the type's length range. The content is
// deliberately not an operand: the declared size does not depend on it.
struct CDeclaredStringSize
{
    SimpleType type;
};

// Relates a numeric field's stored bit pattern to its value.
//
// operands: [stored, value, width]
// stored == signExtend(value & mask(width), width)
//
// `stored` is the canonical pattern a peek returns, as a signed 32-bit value;
// `value` is the field's value as the schema denotes it. Folding rejects a
// value outside -(2^(width-1)) .. 2^width-1, matching Rez's write check. The
// reverse direction unfolds a known stored pattern into `value`; `isUnsigned`
// selects zero extension there (255 for a byte holding 0xFF) instead of sign
// extension (-1). Both spellings therefore satisfy the same stored pattern.
struct CFieldValue
{
    bool isUnsigned = false;
};

// A range check.
//
// operands: [a]
// throws unless lo <= a <= hi
//
// The only equation without a result: it derives nothing, so it never
// propagates, and it fails the branch when `a` becomes known outside the
// range. DeRez uses it to keep every position and size inside the resource.
struct CRange
{
    std::int32_t lo = 0;
    std::int32_t hi = 0;
};

using EquationData = std::variant<CConstant, CBinary, CUnary, CPeek,
                                  CFillSize, CAlignSize, CStringSize,
                                  CPrefixedStringSize, CScannedStringSize,
                                  CDeclaredStringSize, CFieldValue, CRange>;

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
    // Array name -> index. Identifier keys are case-insensitive; the spelling
    // of the first key inserted is kept.
    std::map<std::string, std::int32_t, NameLess> indices;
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
    Array,
    ArrayElementsHole,
    SwitchHole
};

struct SequenceData
{
    // Set when the sequence is a selected switch case, so the decoder can name
    // the branch it decoded. noCase for every other sequence.
    std::uint32_t caseIndex = noCase;
};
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
    SymId declared = noSym;   // declared width expression, or a constant for char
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

// DeRez-only. One array field whose element count is not decided yet. The
// children are the realized elements followed by one ArrayElementsHole that
// covers the extent not realized yet. Closing the array rewrites the payload to
// SequenceData, like filling a switch hole.
struct ArrayData
{
    FieldId array = noField;   // the ArrayField in Program
    SymId count = noSym;       // element count; a fact once the array is closed
};

// DeRez-only. The un-realized tail of its parent ArrayData. A leaf with no
// payload state: its size is the space left to realize.
struct ArrayElementsHoleData {};

// DeRez-only. Stands for an unresolved switch branch.
struct SwitchHoleData
{
    FieldId sw = noField;      // the SwitchField in Program
};

using NodePayload = std::variant<SequenceData, LabelData, IntFieldData,
                                 StringFieldData, FillData, AlignData,
                                 ArrayData, ArrayElementsHoleData,
                                 SwitchHoleData>;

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
        overloads{
            [](const SequenceData&) { return NodeKind::Sequence; },
            [](const LabelData&) { return NodeKind::Label; },
            [](const IntFieldData&) { return NodeKind::IntField; },
            [](const StringFieldData&) { return NodeKind::StringField; },
            [](const FillData&) { return NodeKind::Fill; },
            [](const AlignData&) { return NodeKind::Align; },
            [](const ArrayData&) { return NodeKind::Array; },
            [](const ArrayElementsHoleData&)
            { return NodeKind::ArrayElementsHole; },
            [](const SwitchHoleData&) { return NodeKind::SwitchHole; },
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

// Identifier names compare case-insensitively; the subscript path is exact.
struct LabelKeyLess
{
    bool operator()(const LabelKey& a, const LabelKey& b) const
    {
        if(NameLess{}(a.first, b.first))
            return true;
        if(NameLess{}(b.first, a.first))
            return false;
        return a.second < b.second;
    }
};

// A resource fork stores a resource's size in 24 bits, so this is the largest
// resource the format can describe. DeRez needs no input check for it; it is
// the default for ResourceInstance::maxBits, which the Rez output path may
// override.
inline constexpr std::size_t maxResourceBits = std::size_t(1) << 27;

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
    NodeId rootPadding = noNode;   // implicit trailing `align byte` at the root
    SymId rootSize = noSym;
    SymId rootEnd = noSym;   // RootEnd anchor; set by the DeRez driver only

    std::map<LabelKey, NodeId, LabelKeyLess> labels;
    // A count is a symbol, not a number: it is unknown until the array has
    // decided how many elements it has.
    std::map<LabelKey, SymId, LabelKeyLess> counts;

    std::size_t maxBits = maxResourceBits;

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
