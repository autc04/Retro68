# Rez / DeRez / Rizz architecture

Date: 2026-10-19
Status: target architecture; this document is kept up to date as the
architecture evolves.

Companion documents:

- [Rez language notes](2026-10-18-rez-language-notes.md)
- [Rez / DeRez / Rizz implementation plan](2026-10-19-rez-derez-implementation-plan.md)

This document describes the planned final shape of the tools and the shared
core. It is deliberately forward-looking: as-built history and intermediate
states live in the implementation plan, not here.

## Goals and principles

### One front end, one core, three tools

- **Rez** compiles Rez source into resource files: data tree -> bits.
- **DeRez** decompiles resources back into Rez source: bits -> data tree ->
  text.
- **Rizz** formats Rez source canonically and is independently useful:
  source -> canonical source.

All three share:

- the lexer/preprocessor,
- the parser and the `Program` model,
- the expression and schema representation,
- source locations and diagnostics,
- resource-file I/O (`ResourceFiles`).

The symbolic evaluator is shared between Rez and DeRez. Rez and DeRez differ in
which quantities are known and which are constraints.

### Data-oriented C++20

The core is built from append-only arenas and strongly typed IDs, not from
polymorphic object graphs:

- `Id<Tag>` prevents accidentally mixing expression, field, node, symbol, and
  data IDs.
- `Arena<Tag, T>` owns items; IDs are stable indices.
- Direct children live in separate id arenas (`fieldChildren`, `childIds`)
  and are referred to by an `IdList`.
- Recursive structures use IDs and ranges, not recursive `std::variant`
  members or owning pointers.

C++20 is the required language standard. This is a global build setting; if an
older cross-compiler is ever reintroduced, scope the standard to the host
branch rather than reverting it.

### Class layout

A class definition larger than roughly 80 lines must define its non-trivial
methods out-of-line. Only constructors, one-line accessors, and similarly
trivial helpers stay in the class body. This keeps the data members and the
interface visible without scrolling through implementations.

### Layout model

- Every layout node has exactly one independent layout quantity: its symbolic
  **size** in bits.
- Positions form a **chain of shared boundaries**: each sibling boundary is one
  symbol, `start(c_i) == end(c_{i-1})` identically, and `end = start + size` is
  the only relation a field contributes.
- The two implicit anchors are `RootStart = 0` and `RootEnd = resourceBits`.
  In DeRez `RootEnd` is known and is the root's end symbol; in Rez the root's
  end is the free terminal boundary, defined by the content and the implicit
  padding.
- Positions may be memoized as a cache, but are never a second source of
  truth. This is specifically to avoid the class of inconsistency that the
  historical two-pass engine produced.

### Symbolic evaluation

- A `Sym` is a **value**: known or not, and if known, what. It is not a
  computation.
- Equations are separate, immutable objects. The model is a bipartite graph of
  syms and equations, linked by per-sym incidence lists.
- Source-level expressions are **lowered** into equations at instantiation
  time: each occurrence of an `Expr` becomes a chain of equations with an
  explicit operand list. There is no AST interpreter at evaluation time.
- Values propagate through the graph to a fixpoint; a query is a plain read
  once the graph has settled.
- Dependencies are explicit, including the layout state a peek reads. A cycle
  is not diagnosed; it simply leaves its symbols unknown.
- Unknown must never be coerced to zero.
- The number of passes is irrelevant: dependencies are resolved when needed.
- There is no separate forcing stage and there will not be one: the equation
  graph is the propagation stage. Adding an equation enqueues it, deriving a
  value enqueues that symbol's other equations, and `settle` runs the worklist
  to a fixpoint. Reading a value after a settle is a plain read; a forcing pass
  would be a second way to do the same thing, and the data-tree attempt only
  reads what the graph already knows.
- Hard bounds (negative sizes, overflow, maximum resource size) are checked
  before allocation or writing.

### DeRez correctness

For each resource, DeRez emits either:

1. a typed `resource ... { ... };` whose recompilation by Rez is byte-identical
   to the input, or
2. a `data ... { $"..." };` fallback whose recompilation is byte-identical.

Typed output is emitted only when the decoder can reproduce the bytes exactly.
Ambiguity, unsupported features, failed verification, or resource limits fall
back to `data`.

There are **no per-type heuristics**. DeRez features are general mechanisms
over schemas and bit streams. A special-case vertical slice may be used to
validate the framework, but it does not become an architectural pattern.

## Tool overview

```mermaid
flowchart TB
    subgraph FrontEnd[Shared front end]
        L[Lexer and preprocessor in Rez or DeRez mode]
        P[Parser]
        Prog[Program with schemas, expressions, and data]
        L --> P --> Prog
    end

    subgraph Core[Shared symbolic core]
        S[Sym and equation graph]
        E[Expressions and schema traversal]
        Pos[Derived positions and anchors]
        S --- E --- Pos
    end

    subgraph Tools[Tool drivers]
        Rez[Rez driver: data tree to bits]
        DeRez[DeRez driver: bits to data tree]
        Rizz[Rizz formatter: source to source]
    end

    Prog --> Rez
    Prog --> DeRez
    Core --> Rez
    Core --> DeRez
    DeRez -->|data tree| Rizz
    P -->|parsed source| Rizz
    Rez --> RF[(ResourceFiles)]
    DeRez --> RF
```

The formatter is shared: Rizz formats parsed source, and DeRez formats the data
tree it decodes. Both use the same canonical output rules.

## Front end

### Lexer and preprocessor

- Boost.Wave performs `#include`, macro expansion, and conditional
  preprocessing before the Rez grammar.
- The lexer has a direction/mode:
  - Rez: `Rez=1`, `DeRez=0`;
  - DeRez: `Rez=0`, `DeRez=1`.
- `true`/`false` and `TRUE`/`FALSE` are predefined.
- Keywords are matched case-insensitively for Rez semantics, but the
  preprocessor remains Boost.Wave (case-sensitive macros). Known differences
  are accepted.
- Identifiers are case-insensitive but keep the spelling they were written
  with: lookups fold ASCII case, while DeRez prints named values and case tags
  with the type definition's spelling. A name spelled as a keyword (for
  example `case Type:`) still reaches the grammar as the canonical lower-case
  spelling; carrying keyword spellings is deferred.
- Identifiers must be context-sensitive: keyword tokens such as `or`, `and`,
  and `read` must be usable as named values, case tags, array names, and label
  names.
- The full manual escape set and the missing operators (`%`, `<`, `<=`, `>`,
  `>=`, `!`, `&&`, `||`) belong to the front end when needed.
- `decimal` and `octal` are language features to add at the front end when
  their consumers exist.
- Locations point at their filename rather than owning it, so filenames are
  interned in the `RezWorld` and outlive the lexer. AST nodes and diagnostics
  keep locations after parsing, so a lexer-owned string would dangle.

### Parser

The parser emits the shared `Program` directly. It does not build a
separate temporary AST.

It must preserve:

- schema structure: type definitions, field lists, arrays, switches, labels,
  fill/align;
- resource-body structure: compounds, cases, and comma/semicolon delimiters;
- source locations on all nodes;
- data expressions as `ExprId`s in the same expression arena as schema
  expressions.

`type ... as ...` aliases a type definition.

Resource IDs, names, and attributes are evaluated in a constant context with
proper diagnostics, not with a null context at parse time.

### Parse modes

Rez and DeRez use the same grammar but different drivers:

- **Compile mode**: a `resource` statement is instantiated and compiled
  immediately (or queued) into a `Resource`.
- **Types-only mode**: type definitions are recorded in `Program`; resource
  statements are ignored or validated but not compiled. DeRez uses this to load
  RIncludes and user type files.

The parser remains a superset of Apple syntax. In particular, top-level
semicolon separators remain accepted even though Apple rejects them; our sample
files are normalized to Apple syntax so they can also be fed to Apple tools.

### Parser and lexer requirements implied by the language

The architecture expects the front end to eventually support:

- preserved resource-body structure and comma/semicolon delimiters;
- a Rez/DeRez mode with the corresponding preprocessor macros;
- `cstring` and the `decimal`/`octal` display attributes;
- context-sensitive identifiers, so keywords can be used as names;
- `%`, `>`, `>=`, `<`, `<=`, `!`, `&&`, and `||`;
- the full string-escape set from the manual;
- parsing of `$$PackedSize`, `$$ResourceSize`, `$$Resource`,
  `$$Format`, and environment variables (implementation may remain deferred);
- subscripted `$$CountOf` and `$$ArrayIndex`;
- `include`, `read`, `change`, and `delete` statements, or explicit
  diagnostics that reject them cleanly;
- the correct `wstring` token mapping;
- source locations on all AST nodes;
- resource IDs, names, and attributes evaluated in a constant context with
  proper diagnostics.

## Shared data model

All core types are in the global namespace, like the front-end types they are
used with.

### IDs, arenas, and ranges

```cpp
template<class Tag>
struct Id {
    using Rep = std::uint32_t;
    static constexpr Rep invalidRep = ~Rep{0};

    Rep value = invalidRep;

    constexpr Id() = default;
    constexpr explicit Id(Rep v) : value(v) {}
    constexpr bool valid() const { return value != invalidRep; }

    friend constexpr bool operator==(Id, Id) = default;
    friend constexpr auto operator<=>(Id, Id) = default;
};

template<class Tag, class T>
class Arena {
public:
    using IdType = Id<Tag>;

    IdType add(T value);
    Range<IdType> addRange(std::span<const T> values);
    T& operator[](IdType id);
    const T& operator[](IdType id) const;
    void truncate(std::uint32_t size);
    std::uint32_t size() const;
};

// A contiguous run of Ids in one arena. Not an Id, and not indexable on its
// own: only the owning arena turns a slot into a value.
template<class IdT>
struct Range {
    IdT first{};
    std::uint32_t count = 0;

    constexpr bool empty() const { return count == 0; }
    constexpr IdT operator[](std::uint32_t i) const;
};

// An arena whose elements are Ids: an id list. The tag names the list; the
// element type names what the list holds.
template<class Tag> struct IdArenaTag;
template<class Tag> using IdArena = Arena<IdArenaTag<Tag>, Id<Tag>>;
template<class Tag> using IdList  = Range<Id<IdArenaTag<Tag>>>;
```

- No implicit conversion between ID kinds.
- No `operator[](std::size_t)` on arenas; callers must construct an ID.
- Arena IDs are stable across vector reallocation; pointers/references are not.
- `truncate` drops the tail. Journal rollback uses it to reclaim objects
  allocated after a checkpoint, so dropped IDs must not be referenced again.
- There are two storage kinds. An `Arena<Tag, T>` holds objects, each
  referenced individually by `Id<Tag>`; allocation order carries no meaning.
  An `IdArena<Tag>` holds *lists*: a list is appended in one `addRange` call,
  so it is always contiguous, and `IdList<Tag>` names that run. Every list in
  the model — field children, layout children, equation operands — is an
  `IdList`.
- `IdList<Tag>` is a handle, not a container. It has no `add`; its
  `operator[]` returns a slot `Id<IdArenaTag<Tag>>`, and the owning
  `IdArena<Tag>` turns that slot into an `Id<Tag>`. `Range` is used nowhere
  else: a contiguous range over an object arena has no meaning in this model.
- Store direct children in an id list:

```cpp
struct TypeDefinition { IdList<FieldTag> fields; };
```

`TypeDefinition::fields` is a list in `Program::fieldChildren`; nested
arrays/switches have their own lists.

Per-instance IDs (`SymId`, `NodeId`, `ScopeId`, `EquationId`, `IncidenceId`)
must not cross the `Program`/`ResourceInstance` boundary. Shared parse IDs
(`ExprId`, `FieldId`, `DataId`) live in `Program`.

### Program

`Program` is the shared, immutable (after parsing) product:

```cpp
struct Program {
    ExprArena exprs;                    // schema and resource-body expressions
    FieldArena fields;                  // all schema fields, any nesting
    IdArena<FieldTag> fieldChildren;    // field lists, one run per list
    DataArena data;                     // parsed resource bodies
    std::map<TypeSpec, TypeDefinition> types;
};
```

A schema expression is a template reused by every array element and every
resource. Concrete occurrences get per-instance symbols and scopes.

### Expressions

Expressions are flat arena nodes:

```cpp
enum class ExprKind {
    IntLit, StringLit, Compound,
    Binary, Unary,
    Identifier,
    CountOf, ArrayIndex,
    Peek,
    ReadFile,
    // planned as needed: ResourceRef, Format, ResourceSize, ...
};

struct Expr {
    ExprKind kind;
    yy::location loc;
    std::vector<ExprId> args;
    std::int32_t intValue;
    std::string text;
    BinOp binOp;
    UnOp unOp;
};
```

Evaluation is a `switch` over `kind`, not a virtual hierarchy. Every
value-producing expression ultimately yields a `Value` (32-bit integer or byte
string) or raises an evaluation failure.

### Schema AST

```cpp
enum class SimpleType {
    Boolean, Byte, Integer, LongInt, Rect, Point, Char,
    PString, WString, String, BitString, CString
};

struct SimpleField {
    SimpleType type;
    std::uint8_t attrs;              // hex/key/unsigned/literal/binary
    ExprId width;                    // bitstring width / string length
    ExprId value;                    // anonymous `= expr`, no input consumed
    std::vector<std::pair<std::string, ExprId>> namedValues;
    yy::location loc;
};

struct ArrayField {
    std::string name;
    ExprId count;                    // declared `[expr]`
    bool wide;
    IdList<FieldTag> fields;         // element schema
    yy::location loc;
};

struct SwitchField {
    struct Case {
        std::string name;
        IdList<FieldTag> fields;
        yy::location loc;
    };
    std::vector<Case> cases;
};

struct LabelField { std::string name; yy::location loc; };
struct FillField { FillUnit unit; ExprId count; bool align; yy::location loc; };

using Field = std::variant<SimpleField, ArrayField, SwitchField,
                           LabelField, FillField>;
```

`IdList<FieldTag>` is a list of field IDs in `Program::fieldChildren`, not a
range into the field arena itself.

### Resource data tree

Resource bodies preserve separators and grouping:

```cpp
enum class DataItemKind { Expr, Compound, Case };

struct DataItem {
    DataItemKind kind;
    ExprId expr;                     // Expr item
    DataId compound;                 // Compound item
    std::string tag;                 // Case item
    DataId caseBody;                 // Case item
    yy::location loc;
};

enum class DataTokenKind { Item, Comma, Semicolon };
struct DataToken { DataTokenKind kind; DataItem item; };
struct DataCompound { std::vector<DataToken> tokens; };
```

This is what makes `{}`, `{,}`, `{;}`, all-constant elements, and
variable-arity elements representable.

DeRez appends decoded bodies to a `Program::data` arena owned by the DeRez
context, so the same `compileResource` oracle can validate them.

### Symbols, equations, and incidences

A `Sym` is a value cell. Equations are separate objects, and the model is a
bipartite graph: each sym links to the equations that depend on it, and each
equation links to its operands.

```cpp
enum class SymState { Unknown, Known };

struct Sym {
    SymState state = SymState::Unknown;
    Value value;
    IncidenceId incidences = noIncidence;  // head of this sym's equation list
    yy::location loc;
};

struct Incidence {
    EquationId equation = noEquation;
    IncidenceId next = noIncidence;
};

struct Equation {
    IdList<SymTag> operands;   // every variable, in order
    EquationData data;         // kind payload; may name a NodeId
    yy::location loc;
};

using EquationData = std::variant<
    CConstant,           // operands: [out]
    CBinary,             // operands: [out, a, b] + op
    CUnary,              // operands: [out, a] + op
    CPeek,               // operands: [out, address, offset, width]
    CFillSize,           // operands: [out, count] + unitBits
    CAlignSize,          // operands: [out, start(node)] + boundaryBits
    CStringSize,         // operands: [out, value] + type (content-derived)
    CPrefixedStringSize, // operands: [out, start] + type (prefix-derived)
    CScannedStringSize,  // operands: [out, start] + limitBits (terminator)
    CDeclaredStringSize, // operands: [out, declared] + type
    CFieldValue,         // operands: [stored, value, width] + isUnsigned
>;
```

- `operands[0]` is the conventional output. Nothing in the data structure
  enforces that: an equation is a relation. `CBinary` solves Add and Sub for
  any operand, derives an unknown factor of Mul when the product is an exact
  multiple (assuming no overflow), and derives an unknown dividend of Div when
  the dividend is an exact multiple of the divisor; `CUnary` solves both of its
  operations for the input; `CFieldValue` derives `stored` or `value`. The
  remaining kinds derive `operands[0]` only. A derived value for an operand that
  is already known is a consistency check performed by the caller.
- Inverses differ in strength. Add, Sub, and the unary operations are exact, so
  their reverse directions are ordinary derivations whose results are checked
  like any other. Mul's and Div's reverse directions are guesses under "the
  operation did not overflow" (Div additionally assumes it did not truncate):
  they run only while the target is unknown and never contradict a known one.
  A divisor is never derived, because many values produce the same quotient. The
  remaining lossy operators are not inverted.
- Structural relations are plain arithmetic. A field's end is its start plus
  its size (`CBinary` Add); a sequence's size is the distance between its
  boundaries (`CBinary` Sub). There are no position-specific equation kinds.
- Equations are immutable after creation. Operand lists live in
  `ResourceInstance::operands`, incidences in an incidence arena. Prepending an
  incidence rewrites the sym's head, which is journaled as a symbol change.
- An incidence normally mirrors an operand. It can also mean "depends on"
  without being an operand: `Journal::addDependency` records a sym that
  evaluation read from outside the operand list. `CPeek` uses this for the
  layout state its bit source reads.
- Incidence lists are singly linked, so a sym's transition queues only the
  equations that depend on it; there is no scan over all equations.
- A hole's size symbol has **no equation**. Nothing determines it, so it stays
  unknown until the hole is replaced by a real subtree.

The abstract operation on an equation is:

```text
tryEvaluate(kind, operand values) -> writes derived values | throws
```

The caller passes the current value of every operand (`const Value*` per
operand, `nullptr` when undecided) and a parallel span of result slots. The
implementation fills in whatever it can derive from that state, including a
value for an operand that is already known, and may throw `EvalError` when the
relation's own rules fail. The caller compares a derived value with the known
one; a mismatch means the relation does not hold. There is one overload per
equation kind; the `EquationData` overload is a `std::visit` dispatcher with
the same contract.

Evaluation is propagation over a worklist of **equations**, not on-demand
recursion. The journal collects work: `addEquation` queues the new equation (so
it is also checked when its operands are already known), and `setSym` queues
every equation that mentions the sym. `GraphEvaluator::apply()` drains the list
and propagates to a fixpoint.

Evaluating an equation builds the operand values, calls `tryEvaluate`, and
writes each derived value into its sym. If the sym is already known, the
derived value is compared with it instead; a difference throws `EvalError` with
the equation's location. Bodies therefore derive whatever the known operands
determine without inspecting the target's state, and there is exactly one
place where a contradiction is detected. A newly known sym queues its incident
equations, so the transition that makes an operand known is what re-checks
every equation that depends on it.

An error belongs to the equation: `tryEvaluate` throws `EvalError` with the
equation's location, and it escapes `apply`. The driver reports it (Rez) or
treats it as a failed branch and falls back to `data` (DeRez). Nothing is
attributed to a sym, so a sym is only `Unknown` or `Known`.

`CPeek` is the one equation that reads state outside its operands. Its bit
source throws `UnknownValue` carrying the sym it was querying; the evaluator
records that sym as an incidence on the equation, and the sym's future
transition queues the equation again. A peek always sign-extends the bits it
read from the requested width to the 32-bit signed value domain; the bit source
itself returns raw bits. This is what `$$Word` over `0xFFFF` sees as `-1`.

`CFieldValue` relates a numeric field's stored bit pattern to the value the
schema denotes, so a schema-supplied field can be checked against the resource
without inventing a separate comparison pass:

```text
CFieldValue [stored, value, width], isUnsigned

fold(value, width)   = signExtend(value & mask(width), width)     // rejects out-of-range
unfold(stored, width) = isUnsigned ? (stored & mask(width))
                                    : signExtend(stored & mask(width), width)
```

`stored` is the canonical pattern a peek returns (already sign-extended), so
both `-1` and `255` are accepted spellings of `0xFF` in a byte field. Folding
rejects a value outside `-(2^(width-1)) .. 2^width-1`, matching Rez's write
check. `value` is the field's schema value; `unsigned` changes only how the
pattern is unfolded, never how it is stored. Width is an operand, so a
`bitstring[n]` with a symbolic `n` participates like any fixed-width type. When
both sides are known and disagree, `tryEvaluate` throws `EvalError`; when one
side is unknown, the known side determines the other. No direction is
privileged and the equation never inspects what its operands *mean*.

`force(sym)` is then a plain query, valid once the pending list is empty:

- `Known`: return the value.
- `Unknown`: throw `UnknownValue`, meaning "the graph settled without deciding
  this". It is the signal of the query surface only; both drivers treat it as a
  failure (Rez reports it, DeRez falls back to `data`).

The `Evaluating` state and the dependency stack are gone, and with them cycle
reporting. A cycle never becomes known, so it simply stalls as `Unknown`. The
Rez driver uses that: a string whose declared width is still unknown after the
graph settles can never resolve, so it falls back to the content length (see
"Sizing and evaluation"). DeRez leaves the value unknown and falls back to
`data`. No cycle analysis is involved.

Unknown results never invalidate known ones. A known sym was derived from
operands that were already known, so nothing decided later can contradict it.
There is no epoch, generation counter, or invalidation pass: deciding a hole
changes the tree and adds syms and equations; it never retracts a value.

Outcomes are therefore:

- **unknown**: `UnknownValue` from a query; the current state does not determine
  the value yet.
- **invalid**: `EvalError` from an equation; the state is contradictory or a
  quantity is invalid. It surfaces during propagation, not as a sym state.
- **known**: a `Value`.

Drivers choose the unknown policy: Rez treats it as an error; DeRez treats it
as "this path cannot proceed yet" and either resolves a hole, tries another
move, or falls back to `data`.

### Expression lowering

Source-level expressions (`Expr` trees) are never interpreted at evaluation
time. Instead, instantiation runs in two passes:

1. **Structure pass.** Walk the schema and data tree. Create all layout
   nodes, register all labels and counts, and record which `ExprId` belongs to
   which field width, value, fill count, etc., along with the `ScopeId` needed
   to lower it. Every instantiate function receives its node's two boundary
   symbols and emits the node's structural relation as it goes: every node,
   leaf or container, contributes `end = start + size`.
2. **Expression pass.** Lower each recorded `(ExprId, ScopeId)` pair into the
   symbol graph.

The order matters only for lowering: all labels and counts are registered
before an expression is lowered, so forward references resolve through the same
tables as backward references.

Lowering rules:

| `Expr` node | Lowers to |
|---|---|
| `IntLit`, `StringLit` | a `CConstant` equation |
| `Binary(op, a, b)` | a `CBinary` equation with operands `[out, lower(a), lower(b)]` |
| `Unary(op, a)` | a `CUnary` equation with operands `[out, lower(a)]` |
| `Identifier(name)` (label) | a `CBinary` Add copy of the label node's `start` |
| `Identifier(name)` (named value) | lower the named value's expression |
| `CountOf(name)` | the count symbol for the named array |
| `ArrayIndex(name)` | a `CConstant` equation from `scope.indices[name]` |
| `Peek(addr, off, w)` | a `CPeek` equation with operands `[out, lower(addr), lower(off), lower(w)]` |
| `ReadFile(path)` | a `CConstant` equation |

Named-value shadowing is resolved at lowering time: the compiler knows the
field and its named values, so it can substitute the named value's
expression directly. If the identifier does not match a named value, it is
a label reference.

After lowering, the graph contains equations and the syms they mention.
`Rez/Core/Expr.{h,cc}` holds the lowering pass, constant-only evaluation
(`evalConstExpr`), and the shared arithmetic primitives (`applyBinary`,
`applyUnary`, `toInt`, `toString`, `literalInt`); the graph itself is
propagated by `Rez/Core/GraphEval.{h,cc}`. The AST walker (`ExprEvaluator`) and the provider
interface (`EvalServices`) no longer exist.

The only driver-specific hook that remains is the bit source for `CPeek`.
`GraphEvaluator` takes a `BitSource&`; `RezBitSource` reads from the symbolic
layout tree and a DeRez bit source reads from the concrete buffer. This is a
narrow interface, not the old provider set: labels and counts are already
resolved at lowering time.

Outcomes are three-valued:

- **known**: a `Value`;
- **unknown**: `UnknownValue`, meaning the current state does not determine
  the expression (including cycles);
- **invalid**: `EvalError`, meaning the expression or its use is definitely
  wrong.

Consumers choose the unknown policy:

- Rez: an unknown value in a required position is an error.
- DeRez: an unknown value means this decode attempt cannot proceed; the
  decoder may try another decision or fall back to `data`.
- Parse-time constant folding in `RezWorld` uses `literalInt` and treats
  any unknown as invalid.

Search policy is separate. It decides which unknown structural quantities to
decide (array counts, switch branches, `$$CountOf` equations), in what order,
and when to backtrack or fall back. The graph only answers what the current
state implies.

`$$read` is lowered to a `CConstant` at instantiation time.
`$$PackedSize` remains unsupported and reports `EvalError`.

### Layout nodes

A node has one inline common layout header and a kind-specific payload. The
header is not a separate struct.

```cpp
enum class NodeKind {
    Sequence, IntField, StringField,
    Label, Fill, Align,
    Array, ArrayElementsHole, SwitchHole
};

struct SequenceData {};
struct LabelData {};

struct IntFieldData {
    SimpleType type;
    std::uint8_t attrs = 0;
    SymId width = noSym;
    SymId value = noSym;
};

struct StringFieldData {
    SimpleType type;
    std::uint8_t attrs = 0;
    SymId value = noSym;
    SymId declared = noSym;   // declared width expression, or a constant for char
};

struct FillData {
    FillUnit unit;
    SymId count;
};

struct AlignData {
    FillUnit unit;
};

// DeRez-only. One array field whose element count is not decided yet. The
// children are the realized elements followed by one ArrayElementsHole that
// covers the extent not realized yet. Closing the array rewrites the payload
// to SequenceData, like filling a switch hole.
struct ArrayData {
    FieldId array = noField;   // the ArrayField in Program
    SymId count = noSym;       // element count; a fact once the array is closed
};

// DeRez-only. The un-realized tail of its parent ArrayData. A leaf with no
// payload state: its size is the space left to realize.
struct ArrayElementsHoleData {
};

// DeRez-only. The switch branch is not chosen yet.
struct SwitchHoleData {
    FieldId sw = noField;      // the SwitchField in Program
};

using NodePayload = std::variant<
    SequenceData, LabelData,
    IntFieldData, StringFieldData, FillData, AlignData,
    ArrayData, ArrayElementsHoleData, SwitchHoleData
>;

struct Node {
    SymId size;              // extent; leaves carry it, sequences derive it
    SymId start;             // boundary shared with the previous sibling's end
    SymId end;               // boundary shared with the next sibling's start
    NodeId parent;           // sibling rank is derived from the parent's child list

    IdList<NodeTag> children;  // this node's run in ResourceInstance::childIds

    yy::location loc;
    NodePayload payload;
};

using NodeArena = Arena<NodeTag, Node>;
```

There is no stored `kind` field: `nodeKind(node)` is derived from
`payload.index()`/a visitor. There is no stored `simpleType`, `attrs`, `width`,
or `value` on every node: those live only in `IntFieldData` and
`StringFieldData`. There is no separate hole arena: `ArrayElementsHoleData` and
`SwitchHoleData` are ordinary payload alternatives in the same `NodeArena`.
There is also no distinct partial-tree type: the same `Node` tree may contain
holes, and completeness is an invariant rather than a type distinction. Nodes
are mutable and are edited in place; every mutation is recorded in the
`Journal`, so a checkpoint captures the state and rollback restores it. A
mutation invalidates earlier states, since there is no immutable snapshot.

`Sequence` is the only grouping kind in a completed layout. There is no
`Compound` or `Switch` node, and no completed `Array` node: `point`/`rect`
values, array elements, and the selected switch case all instantiate as
sequences. A case sequence records its `caseIndex`, so the decoder can name the
branch it decoded. Arrays and switches remain schema constructs (`ArrayField`,
`SwitchField`), but their structure is resolved during instantiation: choosing
a switch branch replaces its hole with a sequence, and an array is an
`ArrayData` node while its count is undecided and becomes a sequence when it
closes (see "Partial layout and holes").

`Node` has no meaningful default payload. Construct it through an explicit
payload, or provide a clearly named `UninitializedNode` alternative if
`Arena::reserve()` is required. Do not default it to `SequenceData`.

Hole payloads are DeRez-only; a Rez layout contains none. A hole is an ordinary
leaf child node standing where an undecoded element sequence or a branch would
go, and it carries no count range or other payload state. It has the same
boundaries and the same structural relation as any other node, so Add reversal
derives its size from them; while the boundaries are unknown, the hole makes
its own size, its parent's size, and every following position unknown. Its
position, when needed, is derived like any other node's. The Step 6 DeRez
instantiator creates holes; a Rez layout never contains any.

Direct children are stored as a run in `ResourceInstance::childIds`, and
`Node::children` is that run. A hole is a normal child node with a hole
payload, not a missing child or a null reference.

Partial-layout invariants:

- Every sequence's child list is complete; holes are explicit children.
- A hole node has no children and no count range.
- Children are ordered, non-overlapping, and cover the sequence's bit range.
- An array hole sits inside its `ArrayData` node, after the elements realized
  to its left and before those realized to its right once back-instantiation
  exists, and the child list stays in source order. The parent of the array
  field still has exactly one child for it.
- There is at most one array hole per array; nested arrays and switches have
  their own holes.
- A hole is removed when it is decided: an array hole when the array closes
  (its elements are already realized), a switch hole once a branch is chosen. A
  completed layout contains no holes.
- A hole is never an overlay on a decoded node; decoded and hole payloads are
  disjoint in the child list.
- A label is a zero-size `Label` node; labels still inside an undecoded hole
  are not nodes yet.

### Positions and anchors

Positions form one chain of boundary symbols:

```text
start(root)  = RootStart (0)
boundary_i   = end(node_i) = start(node_{i+1})
end(node)    = start(node) + size(node)
size(seq)    = end(seq) - start(seq)
```

- A boundary is a single symbol. Siblings share it: `end(c_i)` and
  `start(c_{i+1})` are the same `SymId`, not two symbols linked by an equation.
  A sequence's start is its first child's start; its end is its last child's
  end. The positional pass in `Rez/Core/GraphBuild.cc` assigns `end` top-down
  and leaves the `start` symbols allocated during instantiation untouched.
- Every node contributes exactly one structural equation, `end = start + size`,
  a `CBinary` Add. A container, whose children pin its end, derives its size
  from the same equation by adding in reverse, so there is no second shape and
  no position-specific equation kind.
- DeRez bounds every interior boundary and every node size with a check-only
  equation (one operand, no result; `CRange`): `0 <= value <= resourceBits`.
  It is not a domain propagator: it derives nothing and fails the branch when
  the value becomes known out of range. Value symbols are never bounded,
  because a field's value is any `int32_t`. The bound is the actual resource
  size, not `maxBits`, which is the format limit. Rez lays out known,
  non-negative positions and adds no bounds.
- `RootStart` is a `CConstant 0` equation on the root's start symbol. The
  terminal boundary follows from the chain plus the implicit trailing padding:
  every schema ends with `align byte`. In DeRez that boundary is `RootEnd`, the
  resource size.
- An empty sequence has no extent: its size is the constant zero, and the one
  structural relation pins its two boundaries together.
- The chain can be walked in either direction where the relations allow it:
  Add inversion gives `size = end - start` and `start = end - size`, so a
  position can be derived from a later one. A label reference is an Add copy
  (`start + 0`), so inversion flows through it like any other Add. The implicit
  padding is the last link: `RootEnd = contentEnd + alignSize(contentEnd)`.
  `CAlignSize` is not invertible (many starts share one pad), so `RootEnd`
  alone does not determine `contentEnd`. DeRez's `--force-byte-alignment`
  sidesteps this by omitting the padding node: the declared fields end at
  `RootEnd` directly, which assumes the schema fills the resource exactly.
- A label is zero-size, so its two boundaries coincide in value. Lowering a
  label reference emits a copy of the label's start symbol; there is no
  separate position kind.
- `align` depends on the absolute start; if the start is unknown, the padding
  is unknown. Align works on leaves, whose start symbols are never reassigned.
- `startOf`, `endOf`, and `sizeOf` query already-propagated symbols. An
  unanchored or hole-dependent position raises `UnknownValue`.
- Because every schema ends with `align byte`, `size(root)` is byte-rounded
  and equals the resource size for a well-formed layout. Trailing bytes and
  too-short resources contradict the padding relation; the driver additionally
  checks that the padding bits are zero. With `--force-byte-alignment` there is
  no padding node: a fixed-size last field must end exactly at the resource
  end, so trailing bytes, too-short resources, and a schema ending mid-byte all
  contradict that field's size, and the padding check is skipped.

### ResourceInstance

```cpp
struct ResourceInstance {
    const Program* program;
    DataId body;

    SymArena syms;
    EquationArena equations;
    IncidenceArena incidences;
    IdArena<SymTag> operands;   // equation operand lists

    ScopeArena scopes;
    NodeArena nodes;
    IdArena<NodeTag> childIds;  // layout child lists

    NodeId root;
    NodeId rootPadding;      // implicit trailing `align byte`
    SymId rootSize;
    SymId rootEnd;           // RootEnd anchor; set by the DeRez driver only

    std::map<LabelKey, NodeId> labels;
    // A count is a symbol, not a number: it stays unknown until the array has
    // decided how many elements it has.
    std::map<LabelKey, SymId> counts;

    std::size_t maxBits;
};
```

`Scope` holds the current field, the array subscript path, and array-name to
index mappings. Labels and counts are keyed by name plus subscript path, so
nested arrays with the same name do not collide. Subscripts are concrete
`int32_t`; symbolic indices for back-decoded elements are a future
generalization.

In both a completed Rez layout and a partial DeRez layout the label map points
at the zero-size `Label` node. Label keys always use concrete subscript paths;
a label whose index is not yet known is kept pending on the node that owns it
until the index resolves (see "Labels during decoding").

The count map points at a count symbol, never at a number. Rez pins that symbol
to the realized element count with a constant equation, and a declared count is
the same fact from the other side: `count == declared`, so a mismatch is a
contradiction rather than a separate post-pass check. In DeRez the symbol stays
unknown until the array's moves decide it.

### Journal and rollback

All mutations of a `ResourceInstance` go through `Journal`
(`Rez/Core/Journal.h`): symbol allocation, symbol state and value changes, node
allocation and field writes, scope allocation, equation and incidence
allocation, operand-list and child-list appends, and label and count entries.
The journal is an undo log whose entries are a `std::variant`:

- an **allocation** entry, recording the container and the size it had before
  the allocation; undoing it truncates the arena or vector;
- a **symbol change** and a **node change**, recording the old object (a symbol
  change also covers the incidence-list head rewritten when an equation is
  created);
- a **label change** and a **count change**, recording whether the key existed
  and its old value, so an overwrite is restored correctly.

`Journal::checkpoint()` pushes the current journal top onto a stack inside the
journal; `Journal::rollback()` pops it and undoes entries in reverse. Callers
never hold checkpoint values. Because an allocation entry carries the saved size,
rollback needs no separate snapshot of the arenas.

The journal also collects evaluation work. A new equation is queued, and
`setSym` queues every equation that mentions the sym.
`takePendingEquations()` moves the list to the evaluator, so a checkpoint is
only meaningful when the graph was settled first: at that point nothing is
pending, and rollback only has to drop the work the rolled-back move created.
`GraphEvaluator::apply` clears its own worklist before propagating a failure,
so a rolled-back equation id is never evaluated.

The journal is not optional: Rez journals every mutation too, although it never
takes a checkpoint and never rolls back. This keeps the journaled and
unjournaled paths from diverging.

This supports strict depth-first search only. Rollback restores the state and
reclaims branch allocations, but an abandoned state is not kept alive; branch
comparison or non-DFS search would require a different design.

## Rez driver

### Instantiation

Schema x data -> layout.

Every instantiate function takes the node's two boundary symbols (`start`,
`end`) and returns a node whose boundaries are exactly those. A field list
allocates one shared boundary symbol per gap before instantiating the children,
so neighbouring siblings share a symbol and no linking equation is needed.

- `Sequence`: walk fields; value-consuming fields consume data items;
  constants consume nothing. Each child gets a pair of adjacent boundaries.
- `Array`: split the grouped data tree into elements using declared
  separators and the element schema, then instantiate the elements as a
  sequence. Each element is a nested sequence with a subscript and
  `ArrayIndex`. The element count is only discovered while consuming the
  stream, so each element gets a fresh trailing boundary; the last one is
  linked to the array's end with a zero-distance relation. The count symbol is
  created before the elements, so an element expression can refer to it, and
  the realized count pins it afterwards; a declared count is the same fact from
  the other side (`count == declared`).
- `Switch`: select the compiled case by the data tag and instantiate its
  fields as a sequence with the switch's boundaries.
- `Label`: create a zero-size node and register it in the label table.
- `SimpleField`: create the node; record width/content/value expressions
  for lowering.
- `Fill`/`Align`: create the node; record count expressions for lowering.

Structural relations are emitted during instantiation: every node contributes
`end = start + size`, and a sequence's size follows from that same relation
because its children pin the end. An empty sequence's size is the constant
zero. The root's start is the constant zero and its end is defined by the
implicit trailing `align byte`; in DeRez that end symbol is `RootEnd`, the
resource size.

**Pass 2 — lowering:**

For each expression recorded in pass 1, lower it into the symbol graph
(see "Expression lowering"). All labels and counts are registered by this
point, so forward references resolve through the same tables as backward
references.

### Sizing and evaluation

- Fixed ints/booleans/bitstrings: width.
- `point`/`rect`: 2/4 times 16 bits.
- Strings: five cases, decided at instantiation.
  - **Declared width** (`CDeclaredStringSize [out, declared]`): the size is the
    declared width, capped per type, plus the type's prefix. The content is not
    an operand — the declared size does not depend on it. This is the only
    sizing route that needs no content, and therefore the only one available in
    DeRez.
  - **Prefix-derived** (`CPrefixedStringSize [out, start]`, DeRez only,
    `pstring`/`wstring` without a declared width): the size is the prefix read
    at the field's start, plus the prefix's own bytes. The content is not an
    operand either.
  - **Terminator-derived** (`CScannedStringSize [out, start]`, DeRez only,
    `cstring` without a declared width): the size is the first NUL found between
    the field's start and the resource end, inclusive of the terminator.
  - **Content-derived** (`CStringSize [out, value]`, Rez only): the size is the
    content after the type's caps, plus the prefix.
  - **Neither**: no equation; the size comes from the structural `end =
    start + size` relation.
  - A declared width is the **content area**, not the logical length. A
    `pstring`/`wstring` prefix holds `min(content length, declared)`, and the
    content is NUL-padded to the declared area; the field still occupies
    `declared` bytes plus the prefix. A `cstring` gains its terminator only
    when the content is shorter than the declared area; if it fills the area
    exactly, the terminator is missing. Truncation and a missing terminator
    are warnings, not errors. Without a declared width, the `pstring`/`wstring`
    prefix holds the content length after the type's cap.
  - A width expression that is a compile-time constant becomes a constant size
    at instantiation, using the same `declaredStringBits` helper as the declared
    equation.
  - If a declared width is still unknown once Rez's graph has settled, the
    field can never be sized from it (Rez has no holes and adds no equations
    after instantiation, so the only cause is a dependency cycle). The driver
    then gives the size the content equation and drops the declared width from
    the node, so sizing and emission agree. The pass repeats while it changes
    something, since one fallback can unblock another field's width. The
    width that later resolves is ignored; comparing it with the fallback size
    is future contradiction-detection work.
- `pstring`/`wstring`: length header plus content.
- Arrays: sum of element sizes.
- `Align`: `(boundary - start % boundary) % boundary`.

### Content and peeks

`$$Word`/`$$Long`/`$$BitField` lower to `CPeek` nodes in the symbol graph.
When evaluated, a `CPeek` reads from the symbolic content provider, not only
from an already-materialized buffer. This handles forward references and
values needed before materialization. The provider walks the layout tree,
computes the relevant positions, and extracts bits.

Those positions are not operands of the peek equation. `BitSource::readBits`
therefore throws `UnknownValue` carrying the sym it was querying, and the peek
records that sym with `Journal::addDependency`. Because the walk stops at the
first undetermined sym, one incidence is enough: the peek is retried when that
sym becomes known, the next attempt records the next blocking sym, and so on
until the read succeeds. This is what makes forward peeks (`Issue250`) work.

### Materialization

1. Read `sizeOf(root)`.
2. Reject negative sizes and sizes over the configured limit.
3. Allocate a `BitWriter` with the resolved size.
4. Emit recursively in source order.
5. Verify the final write position equals the resolved size.

The default maximum resource size is 16 MB (the classic resource-file limit),
overridable for experimentation.

## DeRez driver

### Inputs

- One resource file, read through `ResourceFiles` (raw resource fork,
  AppleSingle/AppleDouble, MacBinary, Basilisk sidecar, etc.).
- Zero or more type files and include paths, parsed in types-only mode into a
  `Program`.
- `--force-byte-alignment`: omit the implicit trailing `align byte`, so the
  declared fields must end exactly at the resource end. This is how a schema
  whose last field has no size of its own (a plain `string`) is decoded while
  reversing the alignment is not implemented.
- `--debug-comments`: embed the reason for a `data` fallback next to the
  emitted statement as Rez `//` comments. When a best-effort decoded body
  exists it is included as a comment block, and a round-trip mismatch names the
  first differing byte and bit plus short hex windows of the input and the
  recompiled bytes. The comments are valid Rez, so the output still parses.
  The option is off by default; ordinary output is unchanged.

Unknown types or types that fail to parse fall back to `data`.

### Decode context

A DeRez attempt owns:

- the resource bytes, exposed through a `BitSource` for `CPeek`;
- one `ResourceInstance` (layout tree, symbols, scopes, labels, counts);
- one `Journal`, which records every mutation of that instance;
- one `GraphEvaluator` over the instance;
- the search budget and diagnostics.

There is no input size limit: a resource fork stores a resource's size in 24
bits, so `ResourceInstance::maxBits` (from the format bound) needs no check and
no runtime knob.

There is no separate decode position and no binding store: positions are
symbols derived from the layout anchors, and decisions are recorded in the
instance and the journal. The Step 3 direct decoder and its `DeRezContext` have
been removed; the layout-first driver is the only DeRez path.

### General decode model

Decoding is a constraint problem over the schema, the blob, and the anchors:

- The blob provides observed field values and fixed content.
- Schema constants provide checks; the constant `key` field inside a switch
  case is what selects a branch.
- Labels are zero-size nodes placed at boundaries; their positions are derived
  from the anchors.
- `$$CountOf` and computed fields relate observed values to unknowns.
- Both `RootStart` and `RootEnd` are known, so a region can be constrained from
  either side through Add/Sub inversion. The implicit trailing `align byte` is
  the one link that cannot be solved backwards, so a position near the end has
  to follow from the declared fields' relations rather than from `RootEnd`
  alone.

The architecture supports these general capabilities, whether or not they are
implemented in a given milestone:

1. **Straight-line decoding** for schemas whose sizes and counts are known
   from constants or earlier fields. The layout is instantiated up front and
   read sequentially.
2. **Anchored reads** for fields whose position is determined by a known
   anchor even though the preceding region has unknown size.
3. **Equation solving** over labels and array counts. Add, Sub, exact Mul,
   exact Div, and the unary operations are solved for their operands, so a
   length field can determine a later label, and a stored `$$CountOf` value
   determines its array's count (both directions work; the count reference is a
   copy equation). What remains is an equation with more than one unknown:
   `tryEvaluate` derives nothing then, and such layouts fall back to `data`.
4. **Bounded search** with a deterministic candidate order. Implemented for
   switch branches and for open-ended arrays, both closing and realizing
   elements.
5. **Verification**: every typed result is recompiled and compared with the
   input bytes.

Memoization on `(schema node, bit position)` was considered and is **discarded
until further notice**: the key does not capture the rest of the layout state
(which labels and counts exist, what the siblings constrain), and the journal
has no memo table to invalidate on rollback. The branch budget bounds the
search instead.

None of these may be implemented as a per-type special case. A type-specific
vertical slice may exist temporarily to validate the framework, but it is not
part of the architecture.

### Partial layout and holes

Decoding is incremental in its values, not in its structure: instantiation
does not require knowing addresses. A field can be placed in the tree as soon
as its schema position is known, with its size and position left symbolic.
Only two structural unknowns remain, and therefore there are two hole payloads:

- **ArrayElementsHole** — the extent of an array that is not realized yet. It
  is a leaf with no payload state; its parent is the array's `ArrayData` node,
  which names the `ArrayField` and carries the count symbol.
- **SwitchHole** — an unresolved switch branch. It stores the `FieldId` of the
  `SwitchField`.

A switch hole is an ordinary child node standing where the branch would go. A
switch move replaces it with a sequence that records the chosen case index; the
old hole node, its now-unreferenced size symbol, and its cleared `parent` stay
in the arenas.

An array field is instantiated as one `ArrayData` node, so its parent still has
exactly one child for it and the decoder's one-child-per-field rule
(`decodeFields`) holds. Its children are the realized elements, followed by one
`ArrayElementsHole` covering the extent not realized yet:

```text
parent
└── ArrayData{field, count}        start..end is the array's extent
    ├── element 1                  first realized element
    ├── element 2                  second realized element
    └── ArrayElementsHole          the tail: the space not realized yet
```

The children tile the array's extent through shared boundaries, so no sizes are
summed. The tail hole's size is the space left to realize; Add reversal derives
it from the tail's two boundaries like any other node's size, and it is the
quantity the non-negative bound rejects when an element does not fit.

The count symbol is created when the array node is. For a named array it is
registered under the array's key in the count table, which holds symbols, and
`$$CountOf` lowering copies that symbol the way a label reference copies a
position. A declared count adds `count == declared`, so a schema that fixes the
count makes the closing move forced in either direction; both builders share
that creation. Whether Rez's arrays also adopt the `ArrayData` node is still
open; they stay plain sequences but already carry a count symbol.

Decoding starts by instantiating the type's field list as a sequence. Holes
appear only where an array or a switch has to be decided. The DeRez driver uses
`LayoutBuilder` directly: its data hooks default to the schema-only behaviour,
so arrays and switches become holes; the lowering pass, `Scope`, and the
label/count tables are the same ones Rez uses.

A completed layout contains no holes: closing an array rewrites its `ArrayData`
payload to `SequenceData` and the elements stay its children, exactly as
filling a switch hole rewrites that hole to a sequence.

Holes express uncertainty, not failure. When no moves remain the layout is
complete for the decoder; that is not the same as "no holes": a layout that
still contains one cannot be decoded, so that branch fails and the driver may
fall back to `data`. Nothing is encoded as zero: an unresolved hole makes its
own size, its parent's size, and every following position unknown.

### Moves

A move is one alternative of a decision that advances the layout, recorded as
a journaled mutation of the instance. It is not necessarily a hole fill: a
later kind may choose a value for an under-determined symbol. The driver takes
a checkpoint, applies a move, settles the graph, and either continues the
search or rolls back. Acceptance is decided by the data-tree attempt and the recompilation
check once no moves remain; a move never silently overwrites existing
information, and a conflict fails the move.

Implemented: **choose a switch branch.** A decision is described by a `Choice`:
the shared fields `count` and `exhaustive`, where `count` is the total number of
alternatives (not the remaining ones) and `exhaustive` says whether they are
all the alternatives that exist, plus a kind-specific payload variant.
`execute(choice, index)` takes one alternative. For a switch, `count` is the
case count, `exhaustive` is always true, and the payload is the hole; the hole
is replaced by the selected case's fields on the hole's own boundaries, and the
replacement sequence records the case index (`SequenceData::caseIndex`). No key
field is read: the convention in the type definitions is that each branch
declares its key as a constant-valued field, so a wrong branch contradicts
`CFieldValue` during propagation and is rolled back.

**Decide the array tail.** While the count is unknown, the tail hole offers two
alternatives:

0. **nil** — the array ends here. Assert `size(hole) == 0` (a `CConstant`
   equation on the hole's size, which fails the branch unless the tail is
   already empty), set `count == realized`, detach the hole, and rewrite the
   `ArrayData` payload to `SequenceData`. The `size == 0` assertion is not
   cosmetic: without it the array's extent would no longer be covered by its
   children.
1. **cons** — realize one element at the hole's start and replace the hole with
   the element and a fresh tail on `[element.end, hole.end]`. The element's
   subscript is its one-based position, so its labels and `$$ArrayIndex` are
   concrete; the new tail's size follows from its boundaries. Boundaries are
   immutable because the structural equations hold their symbols: the tail is
   re-created rather than moved, which is also what detaches the old one from
   the tree.

`nil` is tried first, so the search prefers the shortest interpretation. A
wrong `nil` usually fails in the settle that follows the move: the array's end
is already pinned by right-anchoring, or the fields after the array are pushed
forward until a boundary leaves the resource. Where nothing pins the array's
end, several `nil` positions can be locally consistent, and the round-trip
check, which stays outside the search, decides. Growth terminates because every
realized element shrinks the tail and the non-negative bound rejects the element
that does not fit. A zero-size element does not shrink the tail, so the bound
cannot stop that case; the branch budget bounds it today.

When the count is known — from a declared count, from a `$$CountOf` value read
back out of the resource, or from a size relation — the decision has a single
alternative: realize `count - realized` elements (possibly none) and close. It
is safe, so it takes the safe batch. That alternative settles after every
element, because otherwise the loop would grow past the end before the tail's
bound is evaluated.

Cost: every realization rewrites the array node's child run, so growing k
elements copies O(k^2) node ids, and a known count settles once per element.
Fine at the current scale; if a large array ever matters, the run update is the
place to start (append to the last run, or keep the run per element).

Not implemented, later:

- **Instantiate an element at the back.** Realize one element anchored by the
  array's end, insert it after the tail hole, and move the hole's end
  backwards. Its index is `count - rightElements`; while the count is unknown
  its index and labels are symbolic.
- **Count ranges.** An approximate size could bound the number of elements a
  hole can still produce. Not needed while `nil`-first and the non-negative
  bound keep the search finite.
- **Element grouping for back-realized elements.** Front-realized elements have
  concrete subscripts; a back-realized one would not, until the count is known.

A move is **safe** when it can be taken at any time: `exhaustive && count == 1`.
There is nothing to fall back to, so it creates no choice frame, and a failure
below it fails the enclosing decision. Every other move is **tentative**. The
last alternative of a set that offered several is not safe — taking it earlier
would have been an arbitrary pick — even though, once the others have failed,
its failure ends the decision rather than moving on.

The loop is: settle; scan the layout once for decisions; apply every safe one
(re-checking it against the instance) and, if any was applied, scan again;
repeat until a scan yields no safe move. That scan's tentative list is then
fresh. Pick one by priority (document order breaks ties; switches are favoured
because a wrong branch usually dies in the settle that follows) and try its
alternatives in order, checkpointing and rolling back each failure. The scan
does not materialise alternatives; they exist only as an index passed to
`execute`. After an accepted move the loop scans again rather than reusing a
stale list. A stall (an unknown value) does not disprove the branch, but for
control flow it also ends the attempt. When no moves remain the search attempts
the reconstruction; a layout that is still incomplete fails that branch and the
next combination is tried. The recompilation check runs once on the surviving
tree.

A replaced hole keeps its node but loses its parent (journaled), so a choice
captured earlier can tell that it no longer applies. With a full re-scan after
every accepted move that check is defensive only; it becomes load-bearing with
the deferred enqueue mechanism.

The move budget (`maxSearchBranches`) bounds finite but exponential layouts and
counts only tentative moves; safe moves fall out of the state and need no
budget. It is not a termination measure for zero-size elements, which are
simply not supported. Decisions are not independent: a value that becomes
known can turn an array hole from "instantiate an element" into "instantiate
everything", and a move can create new decisions inside the layout it inserts.
That is why the move set is re-derived after every accepted move rather than
fixed per hole.

### Labels during decoding

A label is identified by `(name, subscript path)` and marks the position
between two siblings, not either node.

- A label is represented by a zero-size `Label` node placed between its
  neighbours. Its position is the node's `start` boundary, the same symbol the
  previous sibling ends on; labels need no separate position identity.
- A label can be represented as a zero-size `Label` node immediately, including
  at a hole edge. Whether its position is known depends on the anchors: a
  hole's size has no equation, so a right-edge position is known only when it
  is derived from an end anchor.
- Instantiating an element preserves the `Label` nodes on the edge it moves.
  Labels in the undecoded interior are not nodes yet; they are created when
  that interior is instantiated.
- Instantiating an element at the back of an array is the hard case: the
  element index is `total - rightElements`, where `rightElements` is the number
  already realized to its right, and may be unknown. The `Label` nodes inside
  the decoded element are placed normally, but their label-table keys are
  **pending**: each key holds the symbolic value (`SymId`) of every unresolved
  path component. When the total count is resolved, the symbolic values are
  queried, the concrete path is formed, and the key is inserted (or checked for
  conflict). If the count is never resolved and the label is needed, the
  decode cannot complete. Elements instantiated at the front have concrete
  indices and are inserted immediately.
- Binding a key to two different positions fails the move; binding it twice to
  the same position is a no-op. Because table keys are concrete, label and
  `$$CountOf` lookups never need symbolic-index normalization.
- All label-table keys are concrete. Symbolic index values exist only inside
  pending labels, never as map keys.

**Implementation status: only concrete subscripts exist.** A label or count key
is formed from `Scope.path`, whose components are plain `int32_t`; an explicit
subscript such as `$$CountOf(A[2])` or `foo[2]` is constant-folded when it is
lowered. A non-constant index is therefore not supported: `$$CountOf(A[i])`
with a symbolic `i` cannot be lowered, and `$$ArrayIndex` still lowers to a
constant taken from the scope. The pending-key design above is exactly the
gap: it is what a back-realized element (index `count - rightElements`) needs,
and it is not implemented yet.

### Bindings and verification

A decode state is the journaled state of a `ResourceInstance`: the layout
tree, symbols, scopes, and label/count tables. A move may add information but
must be consistent with what is already recorded; a conflict fails the move and
the caller rolls back. There is no binding store, no split-point table, and no
remaining-count invariant, because element counts and boundaries are not
stored. Backtracking restores an earlier state through the journal.

Completeness is not success by itself. The authoritative check is rendering
the completed tree and comparing the result with the input bytes. A mismatch
means the move sequence was wrong; the search continues with another candidate
or the resource falls back to `data`.

Backtracking is much cheaper when a bad branch dies early. DeRez therefore
checks a schema-supplied field value against the field's own bits at
instantiation, rather than waiting for the final comparison: for a numeric
field with a schema value, instantiation allocates a **stored** symbol and
emits two equations on it:

```text
stored == CPeek(start, 0, width)          // the bits, sign-extended
stored == CFieldValue(value, width)       // the schema value, folded
```

The field's own value symbol stays the schema expression; the two directions
meet in `stored`. When the schema value and the resource disagree the folded
value and the peek collide during propagation, so the error surfaces before
the data-tree attempt and the `data` fallback. This is a field-read form that
carries the field's numeric semantics, not a raw bit comparison.

This covers every numeric field in the instantiation path: `boolean`, `byte`,
`integer`, `longint`, and `bitstring` (whose width may itself be symbolic).
Strings, `char`, `point`/`rect`, and named-value output still need their own
field-read semantics, so their schema values are not checked yet. Reversal into
an unknown schema expression is wired but only becomes effective for
layout-derived expressions once `CBinary` learns to solve for its other
operands.

The final render/compile comparison remains authoritative.

The layout-first Step 6 driver has replaced the direct Step 3 decoder. It
reuses the same lowering pass, `Sym` graph, and round-trip oracle.

### Decode rules

These rules describe what each field contributes. They apply while the layout
is instantiated and again when the data tree is attempted; they are not a
cursor-based left-to-right decoder.

- **Value-consuming simple field**: resolve width, read the bits at the
  field's derived position. Interpret signed/unsigned according to the schema;
  match a named value or emit a numeric literal in the declared radix. The next
  field is its sibling in the layout.
- **Constant/default field**: its width contributes to the layout; it emits
  nothing. A numeric field's value is checked against its bits through
  `CFieldValue` as soon as the layout is instantiated; strings, `char`, and
  compounds defer that check.
- **`key` field**: a constant-valued field inside a case body. It is not read
  specially; the value check above is what makes a wrong branch fail.
- **`char`**: read 8 bits; emit a one-character string or named string value.
- **`pstring`/`wstring`**: read the length header and content. A declared
  width bounds the value: the logical length is `min(prefix, declared)` and
  bytes beyond the declared content area are trailing data. Without a declared
  width the prefix alone sizes the field (`CPrefixedStringSize`).
- **`cstring`**: a declared width is the whole content area; the value is
  those bytes with trailing NULs stripped, and embedded NULs are content (as in
  Apple's DeRez). Without a declared width the field ends at its first NUL
  (`CScannedStringSize [out, start]`, DeRez only). The field's own end is not a
  usable scan bound — finding it is what the equation is for — so the payload
  carries the resource end. A later field's NUL cannot precede the terminator,
  and a size that would leave the rest of the layout unfilled is a
  contradiction. No NUL before the resource end is an error, so the resource
  falls back to `data`, as in Apple when a field follows.
- **`string[n]`**: read n bytes.
- **`string`/`hex string` without a length**: the field has no size of its own;
  its extent is the layout's. It is decodable once both boundaries are known:
  `start` from the predecessor, `end` from the next sibling's `start` (or from
  the sequence's `end`). A fixed-size follower and a back anchor are enough; a
  variable-size follower leaves it ambiguous. This needs `end = start + size`
  solved for `size`, because the field has no size equation of its own. A
  *trailing* plain string therefore needs `--force-byte-alignment`: otherwise
  its end would come from reversing the implicit align.
- **`string[expr]`**: the declared length is an expression over positions. As a
  relation it is tautological — the end boundary encodes the same fact — but it
  is a computation once those positions are known, and the independent back
  anchor is what pins the value. The field's size equation is `size = declared`
  (`CDeclaredStringSize`), so it needs no content symbol and works in DeRez.
- **`hex string`**: emit `$"..."`.
- **`point`/`rect`**: read 2/4 integers and emit a compound.
- **`fill`/`align`**: skip the bits; emit nothing.
- **`label`**: the label's position is its node's derived position; record it
  under the current subscript path.
- **`array`**: instantiate the array node with its count symbol and one tail
  hole; the moves then decide. A known count makes closing a single safe move
  that realizes all remaining elements. An unknown count is `nil`-first and
  `cons` at the front (at the back too, once back-instantiation exists); a named
  count can also be recovered from an equation (future solver). Each realized
  element gets its scope with its index. The decoder emits the elements as one
  compound item, flat: each element's values in order, terminated by a
  separator. Only a terminator can carry the position of an element whose
  fields are all constant, since those emit nothing; DeRez then writes commas
  between elements and a lone `;` for a single value-less one.
- **`switch`**: every case is a move alternative; the branch that fits is the
  one whose constant key field agrees with the stored bits. The selected case's
  sequence records its index, so the decoder emits a `Case` item (tag plus
  body) without inferring the branch from the data. Nested switches are
  separate holes filled by their own moves.

### Data tree and output

When no moves remain, the search attempts to build a data tree from the layout,
the evaluated symbols, and the resource bytes, using the same
`DataItem`/`DataCompound` shapes as the parser. The attempt is the terminal test
of a branch: it succeeds only if the layout is complete and every position and
value it needs is known. Otherwise this combination of moves did not resolve the
resource, and the search backtracks. The attempt queries symbols on demand (the
journal's pending list is applied before any query).

The decoder appends the trees it builds to the program's data pool, so each
attempt snapshots the pool's size and truncates back to it on failure. Only a
successful tree survives.

The tree can be:

- rendered by the shared document/layout backend (Step 2a-i), and
- passed to `compileResource` for byte comparison.

That byte comparison is the driver's final safety check, outside the search. A
mismatch means a decoded tree that recompiles differently, which is treated as a
whole-resource fallback: it is not attributed to one decision, so it does not
backtrack.

If no combination yields a complete tree, or the recompilation differs, DeRez
emits a `data` statement instead.

A `data` statement is the only representation for an arbitrary bit sequence
that does not correspond to the schema. `$"..."` is a string/hex-string
*value*, accepted only where a matching string field exists; it is not a raw
subrange placeholder. A fallback is therefore always whole-resource: typed
decoding either produces a complete `resource` statement or the driver
discards the partial layout and emits `data`. There is no partially typed
statement with a raw interval.

### Diagnostics

- `--verbose` reports why a resource used the fallback on standard error;
  `--debug-comments` writes the same explanation into the output itself as
  `//` comments next to the `data` statement.
- On a round-trip mismatch the diagnostic names the first differing byte and
  bit, both byte-string sizes, and eight-byte hex windows starting at the
  difference.
- When evaluation fails, the message is prefixed with the source position of
  the equation that detected the failure (`EvalError::location`, formatted as
  `file:line:column`). Failures without a source position (no interpretation
  found, round-trip mismatch, compile failure) carry no prefix.
- Diagnostics identify the resource, type, field/label, and the failed
  constraint. A fallback is not a crash and should be explainable.
- If no type files are supplied, DeRez emits data-only output. There is no
  separate `--data-only` switch.

## Document/layout primitives

DeRez output printing (Step 2a-i) and Rizz source formatting (Step 2a-ii) share
one small document algebra. These primitives handle layout only; Rez spelling,
escaping, and hex formatting remain separate helpers.

### Document algebra

```cpp
enum class DocKind {
    Empty,
    Text,        // exact text, no newlines
    Concat,      // sequence of docs
    Line,        // space when flat; newline + indentation when broken
    SoftLine,    // nothing when flat; newline + indentation when broken
    HardLine,    // always newline + indentation
    Indent,      // increase indentation by one level
    Align,       // set the line-break column to the current column
    Group,       // try flat; break if it does not fit
    IfBreak      // choose a doc based on the enclosing group's mode
};

struct DocNode {
    DocKind kind = DocKind::Empty;
    std::string text;                 // Text
    DocId first = noDoc;              // unary / IfBreak broken branch
    DocId second = noDoc;             // IfBreak flat branch
    std::vector<DocId> children;      // Concat
};

using DocArena = Arena<DocTag, DocNode>;
```

The arena/ID representation matches the rest of the core. A simple recursive
value type would also work; the important part is the algebra, not the storage.

### Combinators

```cpp
DocId text(DocArena&, std::string_view);
DocId empty(DocArena&);
DocId line(DocArena&);
DocId softline(DocArena&);
DocId hardline(DocArena&);
DocId concat(DocArena&, std::span<const DocId>);
DocId indent(DocArena&, DocId);          // exactly one indent level
DocId align(DocArena&, DocId);
DocId group(DocArena&, DocId);
DocId ifBreak(DocArena&, DocId broken, DocId flat);
```

Higher-level helpers:

```cpp
DocId joined(DocArena&, DocId separator, std::span<const DocId>);
DocId braced(DocArena&, DocId body);
DocId bracketed(...);
DocId parenthesized(...);
```

Rez-specific builders use these primitives:

```cpp
DocId resourceDoc(DocArena&, const Resource&);
DocId dataDoc(DocArena&, const Resource&);
DocId compoundDoc(DocArena&, const DataCompound&);
DocId escapedStringDoc(...);
DocId hexStringDoc(...);
```

`escapedStringDoc` and `hexStringDoc` return a `Text` node for a short value
and a `Group` of `Text` nodes separated by `Line` for a long one; the document
algebra does not know about Rez escaping.

### Indentation model

Both tab-based and space-based indentation are supported.

```cpp
enum class IndentStyle { Tabs, Spaces };

struct RenderOptions {
    int maxWidth = 80;
    IndentStyle indentStyle = IndentStyle::Spaces;
    int indentWidth = 4;      // columns per indent level
    bool finalNewline = true;
};
```

- `indent(doc)` always means **one indentation level**, not a fixed number of
  spaces. Constructs that need deeper indentation nest `indent` calls.
- In `Spaces` mode, one level is `indentWidth` spaces.
- In `Tabs` mode, one level is one `\t`; `indentWidth` is the assumed display
  width of a tab for column calculations.
- `line`, `softline`, and `hardline` emit the current indentation after a
  newline. Normal line-break indentation is therefore `level` tabs or
  `level * indentWidth` spaces.
- `align(doc)` sets the line-break target to the current output column for its
  subtree. Alignment emits full indentation units followed by a remainder:
  - `Tabs` mode: `column / indentWidth` tabs plus `column % indentWidth`
    spaces;
  - `Spaces` mode: exactly `column` spaces.
  This guarantees alignment reaches the exact column without relying on tab
  stops.
- The renderer keeps an indent level and an optional alignment column. A line
  break uses the alignment column when set; otherwise it uses the indent
  level.

### Rendering semantics

- `Text`: emit exactly; it must not contain a newline.
- `Line`: flat -> one space; broken -> newline plus indentation.
- `SoftLine`: flat -> nothing; broken -> newline plus indentation.
- `HardLine`: always newline plus indentation; it cannot be flattened.
- `Group`: render flat if its flat form fits in the remaining width; otherwise
  render broken. Nested groups decide independently.
- `IfBreak`: choose the broken or flat branch according to the nearest
  enclosing group.
- `fits`: walks the document in flat mode, subtracting text widths; `Line`
  counts as one column, `SoftLine` as zero, and `HardLine` ends the check.
- The renderer never emits trailing spaces.

### Use in DeRez

A resource body is a grouped document:

```cpp
group(
    text("{")
    + indent(softline + joined(text(",") + line(), items))
    + softline
    + text("}"))
```

- If the body fits, it stays on one line.
- If not, the group breaks at `line`/`softline` points.
- Nested compounds are their own groups, so an outer break does not force every
  inner compound to break.
- Hex data keeps the existing stable 16-bytes-per-line layout using explicit
  line breaks; generated data should be predictable rather than optimally
  packed.

### Wrapping string values

Rez concatenates adjacent string literals inside a `string_expression`
(`"abc" "def"`, `$"6162" $"6364"`), so a long value is wrapped as several
adjacent literals:

- `escapedStringDoc` splits the value into literals of at most 60 escaped
  columns. Splits fall between whole bytes, never inside an escape sequence.
- `hexStringDoc` splits into 16-byte literals, the same window as a `data`
  statement's hex dump.
- The literals are a `Group` joined by `Line`, so a value that fits stays on one
  line and a value that does not breaks into one literal per line at the
  current indentation. A single literal is emitted directly.
- A failing `fits` includes the wrapped value's flat width, so an enclosing
  group breaks with it instead of printing the rest of the body on the last
  literal's line.
- A long resource name wraps the same way. The name is preceded by a `Line`
  inside an `indent`, so the spec breaks after the `,`:
  `resource 'TYPE' (1,\n    "name", attrs) {`, with the type, ID and attributes
  staying put.

### Reserved for Rizz

Rizz will add a lossless token/trivia layer and may need these extensions:

- `Raw`/`Verbatim` for exact preprocessor directives and multi-line comments;
- `LineSuffix` for trailing comments that stay at the end of a line;
- trivia attachment so comments and blank lines retain their positions.

These extend the same document algebra; they do not replace it.

## Rizz formatter

Implementation status: postponed in the implementation plan (Step 2a-ii).
DeRez depends only on the shared formatting core (Step 2a-i), not on the
lossless source layer.

### Purpose

Rizz is a standalone Rez source formatter. It is independently useful for
keeping schemas and resource descriptions readable and consistent, and it
reuses the formatting backend built for DeRez.

### Representation

Formatting arbitrary Rez source must preserve comments and preprocessor
directives. The compiled `Program` does not retain them, so Rizz uses a
lossless token/CST layer:

- tokens, comments, and directives are preserved;
- nested structures (type bodies, resource bodies, arrays, switches) are
  identified;
- formatting rules operate on the CST, not only on compiled expressions.

DeRez supplies a data tree, which the formatter renders through the same
canonical rules (indentation, line breaking, separators, strings).

### Canonical rules

- Indentation and alignment follow the `Document/layout primitives` model,
  including tab-based and space-based indentation.
- Consistent indentation and brace placement.
- Commas between array elements; a lone `;` for a single all-constant element,
  matching observed Apple DeRez output.
- `resource` and `data` statements with canonical attribute spelling.
- Type codes as character literals when printable, numeric literals otherwise.
- Strings escaped safely; `$"..."` for hex strings; long strings wrapped.
- Named values and radix attributes respected.
- Constants/defaults and `key` fields omitted from decompiled data bodies.
- `wide` affects line breaking only.

### CLI

```text
Rizz [options] input.r
  -o FILE       write to FILE instead of stdout
  --check       exit non-zero if the input is not canonically formatted
  -I PATH       include path (for parse validation)
  -D NAME       preprocessor definition
```

Formatting validation:

- idempotence: `Rizz(Rizz(x)) == Rizz(x)`;
- semantic equivalence: recompiling before and after produces identical
  resources;
- comments and directives survive;
- golden tests for representative files.

## CLI and file formats

### Rez

Current options (stable):

```text
Rez [options] input-file...
  -o, --output FILE
  -a, --append
  -t, --type CODE
  -c, --creator CODE
  -D NAME
  -I PATH
  --copy FILE
  --cc FILE
  -d, --debug
  --max-resource-size BYTES
  --data FILE
```

Input files ending in `.rsrc` or `.bin` are copied as binary resources; other
files are preprocessed and parsed as Rez source.

### DeRez

Options:

```text
DeRez [options] resource-file [type-file...]
  -o, --output FILE
  -I PATH
  -D NAME
  --verbose
  --debug-comments
  --force-byte-alignment
```

The first non-option is the resource file; remaining non-option arguments are
type files. Command-line compatibility with Apple DeRez is a non-goal.

### Rizz

See above.

### ResourceFiles

`ResourceFiles` remains the I/O layer for `Resource`, `Resources`, and
`ResourceFile`. It autodetects raw resource forks, AppleSingle/AppleDouble,
MacBinary, and Basilisk sidecars. Neither Rez nor DeRez should reimplement
file-format handling.

## Cross-cutting design

### Diagnostics and errors

- Core evaluation uses exceptions for failure; drivers convert them to
  diagnostics.
- Cycle reports include the chain (`A depends on B depends on A`) once cycle
  detection exists; at present a cycle stalls as unknown and surfaces as an
  ordinary "value is not determined" diagnostic.
- Structural failures abort the current resource; array-count mismatches are
  reported and compilation may continue where meaningful.
- Every diagnostic carries a source location where one exists.
- A "resource too large" diagnostic is mandatory; no silent giant allocation.
- DeRez fallback reasons are available in verbose mode.

### Determinism

- Source order for fields and array elements.
- Manual precedence for numeric expressions.
- Case-insensitive Rez identifiers.
- No unordered containers on output-affecting paths.
- Deterministic search order for DeRez bounded search.

### Performance

- Worklist propagation visits each sym until it becomes known, O(nodes +
  edges) for acyclic layouts.
- Peeks are local; a tree walk is acceptable at resource sizes.
- DeRez search is memoized on `(schema node, bit position)` and bounded by
  explicit limits.
- Rizz formatting is linear in the token/CST size.

### Size and overflow guards

- 64-bit bit counts and overflow-checked arithmetic.
- Reject negative sizes.
- Output: maximum resource size 16 MB, the largest the 24-bit size field can
  describe; overridable for experimentation.
- Input: no size check. The file format bounds the size, so later checks are
  dead code.
- Zero-width writes handled explicitly; never `1 << (nBits - 1)` for
  `nBits == 0`.

## Design decisions and alternatives

### Chosen: shared symbolic core, separate drivers

The symbolic layout tree plus lazy dependency graph is the smallest conceptual
leap from the previous schema/expression ASTs and directly matches the
language. Rez and DeRez share the schema, expressions, symbols, positions, and
diagnostics; each has its own driver.

### Rejected: patching the two-pass compiler

A minimal patch (resolve already-defined labels in pass 1, never pad from an
unresolved length, add size caps) would fix issue #250 but not the class of
bugs, and would not give us DeRez. It fails to address stale forward
references, convergence, latent hangs/crashes, or the inverse direction.

### Chosen: lower expressions into the symbol graph

Source-level expressions are lowered to equations at instantiation time rather
than interpreted by an AST walker at evaluation time. This makes every
dependency
an explicit operand edge in the graph, which is required for DeRez equation
solving (e.g., `x = Label2 - Label1` must be visible as a `CBinary` equation
over `start2` and `start1`, not hidden inside an opaque evaluation). Lowering
requires two-pass instantiation so that forward label references resolve
through the fully populated label table.

### Rejected for now: fully unified bidirectional constraint solver

A fully symmetric constraint system with unification/interval propagation or
a linear integer solver would be the most principled and could handle multiple
unknowns and ambiguous parses uniformly. It is a much larger project and risks
overengineering. Lowering expressions into the graph is a prerequisite — it
makes the constraint structure explicit — but the solver itself is deferred.
The architecture keeps the graph and decoder boundaries isolated so a solver
can grow later without rewriting the core.

### Chosen: no namespace for the core

The core was first written inside `namespace rez`, but that was removed. It
added qualification noise at every call site and provided no isolation: the
core already depended on the global `TypeSpec`, `ResType`, `Diagnostic`, and
`yy::location`, and the parser and drivers are the only consumers. The core
names are specific enough in this codebase, so the shared model, compiler,
decoder, and formatter live in the global namespace alongside the front end.

### Cycles

- Rez: a cycle in a size or value used for layout stalls as unknown. Rez adds
  no equations after instantiation and has no holes, so an unknown left after
  the graph settles is necessarily cycle-caused. Cycle detection with a
  dependency chain is not implemented.
- Tautological/self-dependent string length: the Rez driver falls back to the
  content length once the graph settles (see "Sizing and evaluation").
- DeRez: an unresolved dependency needed to decode means fallback to `data`.
- Never silently use zero.

### Why peeks read the symbolic graph

A materialized-buffer-only implementation cannot resolve sizes that depend on
values before the buffer exists. Reading from the symbolic content graph
handles backward and forward peeks uniformly and avoids fixed passes.

### DeRez fallback is a feature

Emitting `data` is always correct. It makes DeRez robust while typed decoding
coverage grows, and it provides a permanent differential oracle: the
recompiled bytes must match the input.

## File map

Shared core and tools:

- `Rez/RezParser.yy` — grammar; emits `Program`.
- `Rez/RezLexer.{h,cc}`, `Rez/RezLexerNextToken.cc` — preprocessing and
  tokens.
- `Rez/RezWorld.{h,cc}` — parser state, type registry, resource entry points.
- `Rez/Core/Id.h` — typed IDs, arenas, id arenas and id lists, ranges.
- `Rez/Core/Value.h` — `Value`, expression arena, `BinOp`/`UnOp`,
  `EvalError`.
- `Rez/Core/Model.h` — schema/data arenas, `Program`,
  `ResourceInstance`, `Sym`, `Equation`, layout `Node`.
- `Rez/Core/Bits.{h,cc}` — `BitReader` and `BitWriter`.
- `Rez/Core/Expr.{h,cc}` — expression lowering (`PendingExpr`,
  `lowerExpr`, `lowerExpressions`), constant-only evaluation
  (`evalConstExpr`), shared arithmetic primitives (`applyBinary`,
  `applyUnary`, `toInt`, `toString`), constant folding (`literalInt`),
  `UnknownValue`, and width helpers.
- `Rez/Core/GraphEval.{h,cc}` — `GraphEvaluator` (worklist propagation via
  `apply`, `force` as a query, `tryEvaluate`, positions and sizes, string
  preparation) and the `BitSource` interface for `CPeek`.
- `Rez/Core/Journal.{h,cc}` — the undo journal and its checkpoint stack.
- `Rez/Core/LayoutBuilder.{h,cc}` — the shared layout builder: node and
  symbol creation, boundary assignment, field dispatch, lowering, and the
  data hooks whose defaults build a schema-only layout.
- `Rez/Core/DataCompoundLayoutBuilder.{h,cc}` — the Rez subclass: token
  cursor, value consumption, array elements, switch cases, counts.
- `Rez/Core/Compile.{h,cc}` — the Compiler module: `Materializer` (size
  checks, emission, verification), `RezBitSource`, and `compileResource`.
- `Rez/Rez.cc` — Rez CLI.
- `Rez/DeRez.cc` — DeRez CLI, typed output, and data fallback.
- `Rez/Format.{h,cc}` — document/layout primitives and the DeRez output
  printer (shared with Rizz).
- `Rez/Core/Decompile.{h,cc}` — the layout-first DeRez driver
  (`LayoutDecoder`) and the compile-based round-trip oracle.
- `Rez/CMakeLists.txt` — `RezLib`, `Rez`, `DeRez` (and, planned, `Rizz`).
- `ResourceFiles/*` — resource file I/O.
- `Rez/Test/*` — unit, round-trip, symbolic regression, and issue tests.

Planned additions:

- `Rez/Rizz.cc` — standalone formatter executable (postponed).

## Evolution policy

- This architecture document changes when the target architecture changes.
- The implementation plan records what was actually built, in what order, and
  where it diverged from the plan.
- Divergences are documented and corrected by adding new steps. History is not
  rewritten to pretend a different plan produced the current state.
- DeRez features are added as general mechanisms. If a proposed feature only
  solves one named type, it belongs in a future design discussion, not in the
  architecture.
