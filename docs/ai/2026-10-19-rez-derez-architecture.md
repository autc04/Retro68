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
- Direct children live in separate ID-list arenas (`fieldChildren`,
  `childIds`) with explicit `FieldRange` / child ranges.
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
- Positions are **derived**: a start is an anchor plus the prefix sum of
  earlier sibling sizes; an end is an anchor minus the suffix sum.
- The two implicit anchors are `RootStart = 0` and `RootEnd = resourceBits`.
  `RootEnd` is known in DeRez and solved in Rez.
- Positions may be memoized as a cache, but are never a second source of
  truth. This is specifically to avoid the class of inconsistency that the
  historical two-pass engine produced.

### Symbolic evaluation

- Every unknown is a `Sym` with a data-defined `Computation`.
- Source-level expressions are **lowered** into the graph at instantiation
  time: each occurrence of an `Expr` becomes a chain of `Computation` nodes
  with explicit `SymId` dependencies. There is no AST interpreter at force
  time.
- Forcing a symbol is lazy and memoized.
- Dependencies are explicit; cycles are diagnosed with a dependency chain.
- Unknown must never be coerced to zero.
- The number of passes is irrelevant: dependencies are resolved when needed.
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
        S[Sym and Computation lazy evaluation]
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
- Identifiers must be context-sensitive: keyword tokens such as `or`, `and`,
  and `read` must be usable as named values, case tags, array names, and label
  names.
- The full manual escape set and the missing operators (`%`, `<`, `<=`, `>`,
  `>=`, `!`, `&&`, `||`) belong to the front end when needed.
- `cstring`, `decimal`, and `octal` are language features to add at the front
  end when their consumers exist.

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
    T& operator[](IdType id);
    const T& operator[](IdType id) const;
};
```

- No implicit conversion between ID kinds.
- No `operator[](std::size_t)` on arenas; callers must construct an ID.
- Arena IDs are stable across vector reallocation; pointers/references are not.
- Build children before parents and store direct children in an ID-list arena:

```cpp
struct FieldRange { std::uint32_t first = 0; std::uint32_t count = 0; };
struct TypeDefinition { FieldRange fields; };
```

`TypeDefinition::fields` indexes `Program::fieldChildren`; nested
arrays/switches have their own ranges.

Per-instance IDs (`SymId`, `NodeId`, `ScopeId`) must not cross the
`Program`/`ResourceInstance` boundary. Shared parse IDs (`ExprId`, `FieldId`,
`DataId`) live in `Program`.

### Program

`Program` is the shared, immutable (after parsing) product:

```cpp
struct Program {
    ExprArena exprs;                   // schema and resource-body expressions
    FieldArena fields;                 // all schema fields, any nesting
    std::vector<FieldId> fieldChildren; // direct field IDs per field list
    DataArena data;                    // parsed resource bodies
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
    FieldRange fields;               // element schema
    yy::location loc;
};

struct SwitchField {
    struct Case { std::string name; FieldRange fields; yy::location loc; };
    std::vector<Case> cases;
};

struct LabelField { std::string name; yy::location loc; };
struct FillField { FillUnit unit; ExprId count; bool align; yy::location loc; };

using Field = std::variant<SimpleField, ArrayField, SwitchField,
                           LabelField, FillField>;
```

`FieldRange` indexes the field-ID list, not the field arena itself.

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

### Symbols and computations

```cpp
enum class SymState { Unknown, Evaluating, Known, Failed };

struct Sym {
    SymState state = SymState::Unknown;
    Value value;
    Computation comp;
    yy::location loc;
};

using Computation = std::variant<
    CConstant,      // fixed value
    CBinary, CUnary,
    CStart,         // derived position of a node
    CPeek,          // read bits at a symbolic address
    CSum,           // sum of child sizes
    CFillSize,      // fill unit * count
    CAlignSize,     // padding to a boundary
    CStringSize     // string size from content/length
>;
```

There is no `CEvalExpr`. Every source-level expression is lowered into the
graph at instantiation time (see "Expression lowering" below), so every
dependency is an explicit `SymId` edge.

Forcing rules:

- `Known`: return memoized value.
- `Failed`: propagate failure.
- `Evaluating`: report a cycle with the dependency stack, then fail.
- `Unknown`: mark evaluating, push, compute, memoize, pop.

Evaluation failures are exceptions (`EvalError`, `CycleError`) at the core
boundary; drivers convert them into diagnostics and either abort the resource
or fall back to `data`.

### Expression lowering

Source-level expressions (`Expr` trees) are never interpreted at force time.
Instead, instantiation runs in two passes:

1. **Structure pass.** Walk the schema and data tree. Create all layout
   nodes, register all labels and counts, create size/start symbols for
   every node. Record which `ExprId` belongs to which field width, value,
   fill count, etc., along with the `ScopeId` needed to lower it.
2. **Lowering pass.** For each recorded `(ExprId, ScopeId)` pair, walk the
   `Expr` tree and emit a chain of `Computation` nodes with explicit
   `SymId` dependencies.

Because the structure pass completes before lowering begins, all labels and
counts are already registered when an expression references them. Forward
references resolve through the same tables as backward references.

Lowering rules:

| `Expr` node | Lowers to |
|---|---|
| `IntLit`, `StringLit` | `CConstant` |
| `Binary(op, a, b)` | `CBinary(op, lower(a), lower(b))` |
| `Unary(op, a)` | `CUnary(op, lower(a))` |
| `Identifier(name)` (label) | the `start` symbol of the label's node |
| `Identifier(name)` (named value) | lower the named value's expression |
| `CountOf(name)` | the count symbol for the named array |
| `ArrayIndex(name)` | `CConstant(scope.indices[name])` |
| `Peek(addr, off, w)` | `CPeek(lower(addr), lower(off), lower(w))` |
| `ReadFile(path)` | `CConstant(fileContents)` |

Named-value shadowing is resolved at lowering time: the compiler knows the
field and its named values, so it can substitute the named value's
expression directly. If the identifier does not match a named value, it is
a label reference.

After lowering, the graph contains only `Computation` nodes. `Rez/Core/Expr.{h,cc}`
holds the lowering pass, constant-only evaluation (`evalConstExpr`), and the
shared arithmetic primitives (`applyBinary`, `applyUnary`, `toInt`,
`toString`, `literalInt`); the graph itself is forced by
`Rez/Core/GraphEval.{h,cc}`. The AST walker (`ExprEvaluator`) and the
provider interface (`EvalServices`) no longer exist.

The only driver-specific hook that remains is the bit source for `CPeek`.
`GraphEvaluator` takes a `BitSource&`; `RezBitSource` reads from the symbolic
layout tree and a DeRez bit source reads from the concrete buffer. This is a
narrow interface, not the old provider set: labels and counts are already
resolved at lowering time.

Outcomes are three-valued:

- **known**: a `Value`;
- **unknown**: `UnknownValue`, meaning the current bindings do not determine
  the expression (including cycles);
- **invalid**: `EvalError`, meaning the expression or its use is definitely
  wrong.

Consumers choose the unknown policy:

- Rez: an unknown value in a required position is an error; `CycleError` is
  an `UnknownValue`.
- DeRez: an unknown value means this decode attempt cannot proceed; the
  decoder may try another binding or fall back to `data`.
- Parse-time constant folding in `RezWorld` uses `literalInt` and treats
  any unknown as invalid.

Search policy is separate. It decides which unknown structural quantities to
bind (array ends, switch cases, `$$CountOf` equations), in what order, and
when to backtrack or fall back. The graph only answers what a given set of
bindings implies.

`$$read` is lowered to a `CConstant` at instantiation time.
`$$PackedSize` remains unsupported and reports `EvalError`.

### Layout nodes

A node has one inline common layout header and a kind-specific payload. The
header is not a separate struct.

```cpp
enum class NodeKind {
    Sequence, IntField, StringField,
    Label, Fill, Align,
    FieldsHole, ElementsHole
};

struct CountRange {
    std::optional<std::uint32_t> min;
    std::optional<std::uint32_t> max;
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
    SymId width = noSym;
    SymId value = noSym;
};

struct FillData {
    FillUnit unit;
    SymId count;
};

struct AlignData {
    FillUnit unit;
};

struct FieldsHoleData {
    FieldRange remainingFields;  // the full field list of this hole
    std::uint32_t leftCursor = 0;   // fields placed from the left
    std::uint32_t rightCursor = 0;  // fields placed from the right
};

struct ElementsHoleData {
    FieldRange elementSchema;
    CountRange count;            // remaining elements; total = left + right + count
    std::uint32_t leftElements = 0;   // indices 1..leftElements
    std::uint32_t rightElements = 0;  // indices depend on the total count
};

using NodePayload = std::variant<
    SequenceData, LabelData,
    IntFieldData, StringFieldData, FillData, AlignData,
    FieldsHoleData, ElementsHoleData
>;

struct Node {
    SymId size;              // the only independent layout quantity
    SymId start;             // memoized derived position, not source of truth
    NodeId parent;           // sibling rank is derived from the parent's child list

    std::uint32_t childFirst = 0;
    std::uint32_t childCount = 0;

    yy::location loc;
    NodePayload payload;
};

using NodeArena = Arena<NodeTag, Node>;
```

There is no stored `kind` field: `nodeKind(node)` is derived from
`payload.index()`/a visitor. There is no stored `simpleType`, `attrs`, `width`,
or `value` on every node: those live only in `IntFieldData` and
`StringFieldData`. There is no separate hole arena: `FieldsHoleData` and
`ElementsHoleData` are ordinary payload alternatives in the same `NodeArena`.
There is also no distinct partial-tree type: the same `Node` tree may contain
holes, and completeness is an invariant rather than a type distinction. Nodes
are immutable: a move produces a new root and shares the unchanged subtrees,
so an earlier decode state remains valid.

`Sequence` is the only grouping kind. There is no `Compound`, `Array`, or
`Switch` node: `point`/`rect` values, array elements, and the selected switch
case all instantiate as sequences. Arrays and switches remain schema
constructs (`ArrayField`, `SwitchField`), but their structure is resolved
during instantiation, so a layout needs no node kind to remember it. An
unresolved switch in DeRez will be represented by a hole payload, not by a
layout node kind.

`Node` has no meaningful default payload. Construct it through an explicit
payload, or provide a clearly named `UninitializedNode` alternative if
`Arena::reserve()` is required. Do not default it to `SequenceData`.

Hole payloads are DeRez-only. A Rez layout contains none. The DeRez driver
removes all holes before producing a solved layout or data tree. A hole's two
edges are ordinary derived positions: the left edge is `start(hole)` and the
right edge is `start(hole) + size(hole)`, computed like any other node's
position and possibly symbolic. The current fixed-size decoder resolves them
immediately; the general decoder forces them on demand. The shared Rez driver
never sees holes.

Direct children are stored contiguously in `ResourceInstance::childIds`. A
hole is a normal child node with a hole payload, not a missing child or a null
reference.

Partial-layout invariants:

- Every sequence's child list is complete; holes are explicit children.
- A hole node has no children.
- Children are ordered, non-overlapping, and cover the sequence's bit range.
- A `FieldsHoleData` satisfies
  `leftCursor + rightCursor <= remainingFields.count`. The undecoded schema
  is `remainingFields[leftCursor .. count - rightCursor)`.
- An `ElementsHoleData` has a non-empty remaining count range whose minimum is
  never negative, and `leftElements + rightElements + count.min` as the
  minimum total count.
- A hole whose schema range is exhausted is removed; a `{0,0}` element hole
  disappears; a `{1,1}` element hole is folded into its element schema.
- A completed layout contains no `FieldsHoleData` or `ElementsHoleData`.
- A hole is never an overlay on a decoded node; decoded and hole payloads are
  disjoint in the child list.
- A label is a zero-size `Label` node; labels still inside an undecoded hole
  are not nodes yet.

### Positions and anchors

Positions are terms:

```text
start(root)   = RootStart (0)
end(root)     = RootEnd   (resourceBits)
end(n)        = start(n) + size(n)
start(c_i)    = start(sequence) + sum_{j<i} size(c_j)
```

- A label is the position between two siblings.
- `align` depends on the derived start position.
- A node whose end is anchored can be solved backwards, which is required for
  DeRez.
- `startOf(node, index)` and `sizeOf(node)` force the necessary symbols and
  memoize the result.

### ResourceInstance

```cpp
struct ResourceInstance {
    const Program* program;
    DataId body;

    SymArena syms;
    ScopeArena scopes;
    NodeArena nodes;
    std::vector<NodeId> childIds;

    NodeId root;
    SymId rootSize;

    std::map<std::pair<std::string, std::vector<std::int32_t>>, NodeId> labels;
    std::map<std::pair<std::string, std::vector<std::int32_t>>, std::uint32_t> counts;

    std::size_t maxBits;
};
```

`Scope` holds the current field, the array subscript path, and array-name to
index mappings. Labels and counts are keyed by name plus subscript path, so
nested arrays with the same name do not collide.

In both a completed Rez layout and a partial DeRez layout the label map points
at the zero-size `Label` node. Label keys always use concrete subscript paths;
a label whose index is not yet known is kept pending on the node that owns it
until the index resolves (see "Labels during decoding").

## Rez driver

### Instantiation

Schema x data -> layout, in two passes:

**Pass 1 — structure:**

- `Sequence`: walk fields; value-consuming fields consume data items;
  constants consume nothing. This is the only grouping node kind.
- `Array`: split the grouped data tree into elements using declared
  separators and the element schema, then instantiate the elements as a
  sequence. Each element is a nested sequence with a subscript and
  `ArrayIndex`.
- `Switch`: select the compiled case by the data tag and instantiate its
  fields as a sequence.
- `Label`: create a zero-size node and register it in the label table.
- `SimpleField`: create the node; record width/content/value expressions
  for lowering.
- `Fill`/`Align`: create the node; record count expressions for lowering.

**Pass 2 — lowering:**

For each expression recorded in pass 1, lower it into the symbol graph
(see "Expression lowering"). All labels and counts are registered by this
point, so forward references resolve through the same tables as backward
references.

### Sizing and evaluation

- Fixed ints/booleans/bitstrings: width.
- `point`/`rect`: 2/4 times 16 bits.
- Strings: declared length when resolvable; otherwise content length.
  Self-referential/tautological length expressions fall back to content
  length, matching observed Apple behavior.
- `pstring`/`wstring`: length header plus content.
- Arrays: sum of element sizes.
- `Align`: `(boundary - start % boundary) % boundary`.

### Content and peeks

`$$Word`/`$$Long`/`$$BitField` lower to `CPeek` nodes in the symbol graph.
When forced, a `CPeek` reads from the symbolic content provider, not only
from an already-materialized buffer. This handles forward references and
values needed before materialization. The provider walks the layout tree,
forces the relevant nodes, and extracts bits; cycles are detected by the
graph's dependency tracking.

### Materialization

1. Force `sizeOf(root)`.
2. Reject negative sizes and sizes over the configured limit.
3. Allocate a `BitWriter` with the resolved size.
4. Emit recursively in source order.
5. Verify the final write position equals the forced size.

The default maximum resource size is 16 MB (the classic resource-file limit),
overridable for experimentation.

## DeRez driver

### Inputs

- One resource file, read through `ResourceFiles` (raw resource fork,
  AppleSingle/AppleDouble, MacBinary, Basilisk sidecar, etc.).
- Zero or more type files and include paths, parsed in types-only mode into a
  `Program`.

Unknown types or types that fail to parse fall back to `data`.

### Decode context

```cpp
struct DeRezContext {
    BitReader reader;                 // whole resource
    std::int64_t pos;                 // current bit position
    Scopes scopes;                    // subscripts and array indices
    std::map<LabelKey, std::int64_t> labels;
    std::map<ArrayKey, std::optional<std::int64_t>> counts;
    Diagnostics& diags;
    Limits limits;
};
```

### General decode model

Decoding is a constraint problem over the schema, the blob, and the anchors:

- The blob provides observed field values and fixed content.
- Schema constants and switch keys provide checks and case selection.
- Labels are positions; a decoded field's position determines its label.
- `$$CountOf` and computed fields relate observed values to unknowns.
- Both `RootStart` and `RootEnd` are known, so a region can be constrained
  from either side.

The architecture supports these general capabilities, whether or not they are
implemented in a given milestone:

1. **Left-to-right structural decoding** for schemas whose sizes and counts
   are known from constants or earlier fields.
2. **Anchored reads** for fields whose position is determined by a known
   anchor even though the preceding region has unknown size.
3. **Equation solving** over labels and array counts, including
   `$$CountOf` inversion. Single-unknown equations are solved algebraically or
   by bounded search; multiple unknowns fall back to `data` unless a general
   solver handles them.
4. **Bounded search** for open-ended arrays and ambiguous cuts, with
   memoization on `(schema node, bit position)` and deterministic candidate
   order.
5. **Verification**: every typed result is recompiled and compared with the
   input bytes.

None of these may be implemented as a per-type special case. A type-specific
vertical slice may exist temporarily to validate the framework, but it is not
part of the architecture.

### Partial layout and holes

Decoding is incremental: sizes, counts, and boundaries may not be known when a
field is first encountered. A partial layout records what has been decoded and
leaves the undecoded parts as holes. A hole is both a placeholder and a work
item: it states what schema remains, over which bit interval, and what has
already been placed from each end. Moves operate on holes until none remain.

Decoding starts with one fields hole spanning the whole resource and the
complete field list of the type.

A **fields hole** means "these schema fields have not been placed yet, and
they lie between these two boundaries". Fields may be placed from either end:
decoding from the left places the next field at the left boundary; decoding
from the right places the last remaining field so that it ends at the right
boundary. What has been placed from each side bounds the remaining schema
range. The two boundaries may coincide when only zero-size fields remain.

An **elements hole** means "an unknown number of repetitions of this element
schema lie between these two boundaries". Its count range describes the
elements *still unplaced*; the total count is
`leftElements + rightElements + remaining`. The range can be 0+, 1+, 0 or 1,
or a fixed number. Elements placed from the left have known indices
`1..leftElements`; elements placed from the right have indices determined by
the total and may remain symbolic until it is known. Every element taken from
either end tightens the remaining range.

Holes express uncertainty, not failure. A hole whose remaining schema is
exhausted is removed; an element hole constrained to exactly one element is
replaced by that element. When no holes remain, the layout is a complete,
ordinary layout ready for sizing, emission, and printing.

### Moves

A move is an atomic, pure rewrite of one hole. It either returns a new partial
layout plus a binding delta, or fails and leaves the input unchanged. It never
silently overwrites an existing binding; a conflicting bind fails the move.

1. **Left-shrink fields.** Decode the next left field of a fields hole. If its
   size is determined, place it at the left boundary and shrink the hole. If
   its size is unknown, split the hole at a candidate boundary or defer the
   field to a later resolve. (Safe when the width is determined; a candidate
   split is tentative.)
2. **Right-shrink fields.** Same from the right, in reverse schema order. Used
   for trailing fields and for positions anchored at the resource end. (Safe
   when the width is determined; a candidate split is tentative.)
3. **Left-shrink elements.** Decode one element at the left boundary. This is
   deterministic when the remaining count range has a positive minimum. With
   an open-ended range (minimum 0) it is a tentative branch: it assumes one
   more element and must be verified. Left-placed elements get concrete
   indices and labels. (Safe when the minimum is positive; tentative at 0.)
4. **Right-shrink elements.** Decode one element ending at the right boundary.
   Allowed only when the remaining count minimum is positive, or when an
   anchor or equation proves that an element exists at the right. This
   prevents both ends from consuming the same last element. The new element's
   index is `total - rightElements` where `rightElements` is the count already
   placed from that side; until the total is known, indices and labels inside
   it are symbolic. (Safe under those conditions.)
5. **Close an elements hole.** Assert that no more elements remain: remove the
   hole when the remaining count minimum is zero. The total
   `leftElements + rightElements` must lie in the original count range. For an
   open-ended array this is the "array ended here" branch. (Safe only when the
   remaining maximum is zero; otherwise tentative.)
6. **Resolve a symbol.** Force a size, count, or boundary position from the
   binding store. A resolved count tightens an elements hole; a resolved size
   enables a shrink; a resolved boundary positions it. (Safe: it only
   propagates values the bindings already determine.)
7. **Choose a switch case.** Select a case from an already-decoded key (or
   from a candidate binding) and replace the unresolved switch body with that
   case's fields. (Safe when a decoded key selects exactly one case;
   otherwise tentative.)
8. **Normalize.** Rewrite hole combinations without consuming input: drop
   exhausted holes, fold `{0,0}` and `{1,1}` element holes, merge adjacent
   fields holes, and tighten remaining count ranges after consumption. (Safe.)

Two rules keep the count well-formed: a shrink never reduces the remaining
minimum below zero, and right-shrink is forbidden while the remaining minimum
is zero. Consequently both ends cannot consume the same final element, so a
negative-count hole never exists and no general unification is needed. With a
`[1,1]` element hole, for example, a left-shrink leaves `[0,0]`; that hole is
removed and no right-shrink can occur. With `[0,∞]`, left-shrink and close are
competing branches, and the search must verify the continuation.

Each move is either **safe** or **tentative** in a given state. A safe move is
entailed by the current bindings: the field, element, or case is known to
exist, or the rewrite is equivalence-preserving. It does not guess a size,
count, case, or boundary. A tentative move selects one of several possible
completions and must be verifiable and undoable.

A search strategy should apply safe moves to a fixpoint before trying any
tentative move, then apply the safe closure again after each tentative step.
This is the usual propagation phase of a constraint search: forced work is
shared by all branches. Safe does not mean infallible; a safe move can fail on
contradictory input, which kills the current state and backtracks to the
nearest tentative branch. When two safe moves are symmetric alternatives (for
example, peeling the last element from the left or the right), a deterministic
priority picks one and the other is only revisited if that path fails.

The search policy prefers the left/forward branch and uses right-shrink when a
right anchor makes it necessary; it backtracks when a branch fails. The
whole-resource `data` fallback is considered only after safe and tentative
moves are exhausted. The evaluator answers only what a given set of bindings
implies.

### Labels during decoding

A label is identified by `(name, subscript path)` and marks the position
between two siblings, not either node.

- A label is represented by a zero-size `Label` node placed between its
  neighbours. Its position is the node's derived `start`, produced by the same
  `CStart`/`CSum` machinery as every other position; labels need no separate
  position identity.
- A label adjacent to a hole can be placed immediately. The hole's edge is
  `start(hole)` or `start(hole) + size(hole)`, so a zero-size `Label` sibling
  at that edge has the same derived position.
- Shrinking a hole preserves the `Label` nodes on the edge it moves. Labels in
  the undecoded interior are not nodes yet; they are created when that
  interior is decoded or split.
- Right-shrinking an elements hole is the hard case: the element index is
  `total - rightElements` and may be unknown. The `Label` nodes inside the
  decoded element are placed normally, but their label-table keys are
  **pending**: each key holds the symbolic value (`SymId`) of every unresolved
  path component. When the total count is resolved, the symbolic values are
  forced, the concrete path is formed, and the key is inserted (or checked for
  conflict). If the count is never resolved and the label is needed, the
  decode cannot complete. Left-decoded elements have concrete indices and are
  inserted immediately.
- Binding a key to two different positions fails the move; binding it twice to
  the same position is a no-op. Because table keys are concrete, label and
  `$$CountOf` lookups never need symbolic-index normalization.
- All label-table keys are concrete. Symbolic index values exist only inside
  pending labels, never as map keys.

### Bindings and verification

A decode state is a partial layout plus a binding store. Bindings include
label positions, array counts, switch-case choices, and split points. A move
may add bindings but must be consistent with existing ones; the non-negative
remaining count is an invariant of every state. Backtracking restores an
earlier state.

Completeness is not success by itself. The authoritative check is rendering
the completed tree and comparing the result with the input bytes. A mismatch
means the move sequence was wrong; the search continues with another candidate
or the resource falls back to `data`.

Backtracking is much cheaper when a bad branch dies early. The first
implementation deliberately relies only on the final render/compile
comparison, because that keeps the decode path simple. A later step, not yet
scheduled, adds immediate checks to prune the search tree:

- a constant field is verified against the observed bits as soon as it is
  matched;
- an expression-valued field is verified as soon as its expression becomes
  evaluable.

Those early checks are an optimization, not a second source of truth; the
final render/compile comparison remains authoritative.

The current Step 3/4 decoder is a direct left-to-right path for fixed-size
schemas; it does not use holes. The partial-layout machinery is the target for
general typed DeRez and reuses the same lowering pass, `Sym` graph, and
round-trip oracle.

### Decode rules

- **Value-consuming simple field**: resolve width, read bits. Interpret
  signed/unsigned according to the schema; match a named value or emit a
  numeric literal in the declared radix. Advance.
- **Constant/default field**: skip its width; optionally verify against the
  observed bits. Emit nothing.
- **`key` field**: constant; used for switch selection.
- **`char`**: read 8 bits; emit a one-character string or named string value.
- **`pstring`/`wstring`**: read the length header and content; respect a
  declared length if present; warn or fall back if it disagrees.
- **`cstring`**: scan to NUL within the enclosing scope.
- **`string[n]`**: read n bytes. **`string`/`hex string` without a length**:
  consume to the end of the enclosing scope; only unambiguous at the end of a
  scope.
- **`hex string`**: emit `$"..."`.
- **`point`/`rect`**: read 2/4 integers and emit a compound.
- **`fill`/`align`**: skip the bits; emit nothing.
- **`label`**: record the current position under the current subscript path.
- **`array`**:
  - declared count: evaluate/decode the count;
  - named count recovered from an equation: bind it;
  - open-ended: decode while a complete element fits, with bounded
    backtracking and a continuation check;
  - push/pop subscripts and set the current array index per element.
- **`switch`**: locate the case's `key` field, read its bits, compare against
  each case's constant, select the matching case. Nested switches recurse.

### Data tree and output

The decoder builds a data tree using the same `DataItem`/`DataCompound` shapes
as the parser. The tree can be:

- rendered by the shared document/layout backend (Step 2a-i), and
- passed to `compileResource` for byte comparison.

If decoding fails, consumes the wrong number of bits, fails a constant/key
check, or fails recompilation, DeRez emits a `data` statement instead.

A `data` statement is the only representation for an arbitrary bit sequence
that does not correspond to the schema. `$"..."` is a string/hex-string
*value*, accepted only where a matching string field exists; it is not a raw
subrange placeholder. A fallback is therefore always whole-resource: typed
decoding either produces a complete `resource` statement or the driver
discards the partial layout and emits `data`. There is no partially typed
statement with a raw interval.

### Diagnostics

- `--verbose` / trace modes report why a resource used the fallback.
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

`escapedStringDoc` and `hexStringDoc` produce `Text` nodes; the document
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

Planned options:

```text
DeRez [options] resource-file [type-file...]
  -o, --output FILE
  -I PATH
  -D NAME
  --verbose
  --max-resource-size BYTES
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
- Cycle reports include the chain (`A depends on B depends on A`).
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

- Lazy forcing with memoization is O(nodes + edges) for acyclic layouts.
- Peeks are local; a tree walk is acceptable at resource sizes.
- DeRez search is memoized on `(schema node, bit position)` and bounded by
  explicit limits.
- Rizz formatting is linear in the token/CST size.

### Size and overflow guards

- 64-bit bit counts and overflow-checked arithmetic.
- Reject negative sizes.
- Default maximum resource size: 16 MB, overridable.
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

Source-level expressions are lowered to `Computation` chains at instantiation
time rather than interpreted by an AST walker at force time. This makes every
dependency an explicit `SymId` edge in the graph, which is required for DeRez
equation solving (e.g., `x = Label2 - Label1` must be visible as
`CBinary(Sub, start2, start1)`, not hidden inside an opaque evaluation).
Lowering requires two-pass instantiation so that forward label references
resolve through the fully populated label table.

### Rejected for now: fully unified bidirectional constraint solver

A fully symmetric constraint system with unification/interval propagation or
a linear integer solver would be the most principled and could handle
`$$CountOf` inversion and ambiguous parses uniformly. It is a much larger
project and risks overengineering. Lowering expressions into the graph is a
prerequisite — it makes the constraint structure explicit — but the solver
itself is deferred. The architecture keeps the graph and decoder boundaries
isolated so a solver can grow later without rewriting the core.

### Chosen: no namespace for the core

The core was first written inside `namespace rez`, but that was removed. It
added qualification noise at every call site and provided no isolation: the
core already depended on the global `TypeSpec`, `ResType`, `Diagnostic`, and
`yy::location`, and the parser and drivers are the only consumers. The core
names are specific enough in this codebase, so the shared model, compiler,
decoder, and formatter live in the global namespace alongside the front end.

### Cycles

- Rez: a hard cycle in a size/value used for layout is an error with a
  dependency chain.
- Tautological/self-dependent string length: fall back to content length.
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
- `Rez/Core/Id.h` — typed IDs and arenas.
- `Rez/Core/Value.h` — `Value`, expression arena, `BinOp`/`UnOp`,
  `EvalError`.
- `Rez/Core/Model.h` — schema/data arenas, `Program`,
  `ResourceInstance`, `Sym`, `Computation`, layout `Node`.
- `Rez/Core/Bits.{h,cc}` — `BitReader` and `BitWriter`.
- `Rez/Core/Expr.{h,cc}` — expression lowering (`PendingExpr`,
  `lowerExpr`, `lowerExpressions`), constant-only evaluation
  (`evalConstExpr`), shared arithmetic primitives (`applyBinary`,
  `applyUnary`, `toInt`, `toString`), constant folding (`literalInt`),
  `UnknownValue`, and width helpers.
- `Rez/Core/GraphEval.{h,cc}` — `GraphEvaluator` (force, compute, positions
  and sizes, string preparation) and the `BitSource` interface for `CPeek`.
- `Rez/Core/Compile.{h,cc}` — the Compiler module: `LayoutBuilder`
  (structure pass, lowering pass), `Materializer` (size checks, emission,
  verification), `RezBitSource`, and `compileResource`.
- `Rez/Rez.cc` — Rez CLI.
- `Rez/DeRez.cc` — DeRez CLI, typed output, and data fallback.
- `Rez/Format.{h,cc}` — document/layout primitives and the DeRez output
  printer (shared with Rizz).
- `Rez/Core/Decompile.{h,cc}` — `DeRezContext`, decoder infrastructure, and
  the compile-based round-trip oracle.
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
