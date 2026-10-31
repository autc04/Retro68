Rez Resource Compiler
=====================

A reimplementation of the classic Rez resource compiler.


Known Bugs & Limitations
-----------------

* Other than in Apple Rez, the preprocessor is case sensitive.
* An identifier spelled like a keyword (for example `case Type:`) is printed
  in lower case by DeRez; all other identifiers keep their spelling.

Data structures by role
-----------------------

All core types are in the global namespace, like the older front-end types
(`RezWorld`, `Diagnostic`, `TypeSpec`, `ResType`).

### High-level structures

| Conceptual name | Concrete representation | What it is |
|---|---|---|
| **Parsed program** | `Program` | Everything produced by parsing, shared by all resources: schema AST, expression AST, data tree and type map. Owned by `RezWorld`. |
| **Schema AST** | `Program::fields`, `Program::fieldChildren`, `Program::types`, `TypeDefinition`, `IdList<FieldTag>`, `FieldId` | The parsed `type` declarations. `Field` is a variant of `SimpleField`, `ArrayField`, `SwitchField`, `LabelField`, `FillField`. An `IdList<FieldTag>` is one field list, stored as a run in `Program::fieldChildren`. Immutable after parsing. |
| **Expression AST** | `Program::exprs`, `Expr`, `ExprId` | The parsed expressions from **both** type definitions and resource bodies. Stored in one flat arena; `Expr::args` are `ExprId`s. |
| **Data tree** | `Program::data`, `DataCompound`, `DataToken`, `DataItem`, `DataId` | The parsed resource body: nested `{...}` compounds, `Case` items, expressions, and the comma/semicolon tokens between them. This is the **input** data tree. It is not the layout tree. |
| **Layout tree** (also called **instance tree**) | `ResourceInstance::nodes`, `Node`, `NodeId`, `ResourceInstance::childIds` | The instantiated output structure: sequences, fields, arrays, switches, labels, fill/align. Built from the schema AST × data tree. Each node has a symbolic size; positions are derived. This is what “layout” refers to. |
| **Symbol graph** | `ResourceInstance::syms`, `equations`, `incidences`, `operands`, `Sym`, `Equation`, `Incidence` | A bipartite graph of value cells (`Sym`) and immutable equations. Forcing a sym walks its incidence list and tries each equation. It is a graph, not a tree: an equation relates several syms, and `operands[0]` is only conventionally the output. |
| **Scope table** | `ResourceInstance::scopes`, `Scope`, `ScopeId` | Per-field-occurrence evaluation context: field-local named values, array subscript path, and array-name→index map. |
| **Resource instance** | `ResourceInstance` | One resource's synthesis state: a link to the shared `Program`, its body `DataId`, the layout tree, the symbol graph, the scopes, and the label/count tables. |
| **Output resources** | `Resources`, `Resource` (`Rez/ResourceFork.h`) | The final resource bytes and metadata. |

Terminology used in the notes and code:

- **AST** means the immutable parsed structures in `Program`: the schema AST and the expression AST.
- **Data tree** always means `Program::data` (`DataCompound`/`DataItem`), i.e. the parsed resource body. It never means the layout.
- **Layout tree** or **instance tree** means `ResourceInstance::nodes` (`Node`).
- **Program** is parse-once state shared by all resources; **ResourceInstance** is per-resource state created during compilation.
- Expressions exist in both places: schema expressions are reusable templates, data expressions belong to one resource. Every occurrence is lowered into the per-resource symbol graph; there is no expression interpreter at evaluation time.

At a glance:

```text
Rez source
    | RezLexer + RezParser
    v
Program { schema AST, expression AST, data tree }
    | DataCompoundLayoutBuilder::build (schema AST x data tree)
    v
ResourceInstance { layout tree, symbol graph, scopes }
    | Materializer::forceRootSize / emitNode
    v
resource bytes
```

### Identity and storage

| Type | Meaning | File |
|---|---|---|
| `Id<Tag>` | Typed, non-interconvertible handle (index) | `Rez/Core/Id.h` |
| `Arena<Tag,T>` | Append-only storage; `add`/`addRange`/`reserve`/`set`/`truncate`/`operator[](Id)` | `Rez/Core/Id.h` |
| `ExprId`, `FieldId`, `DataId`, `SymId`, `NodeId`, `ScopeId` | Per-kind handles; `noExpr`, `noField`, … mean invalid | `Rez/Core/Value.h` |
| `Range<IdT>` | Contiguous range of IDs in one arena; never indexed without the arena | `Rez/Core/Id.h` |
| `IdArena<Tag>` | `Arena<IdArenaTag<Tag>, Id<Tag>>` — an arena whose elements are IDs, i.e. storage for one kind of ID list | `Rez/Core/Id.h` |
| `IdList<Tag>` | `Range<Id<IdArenaTag<Tag>>>` — one list in an `IdArena<Tag>`; a handle, not a container | `Rez/Core/Id.h` |

### Parsed input: `Program` (AST + data tree)

Owned by `RezWorld` (`Rez/RezWorld.h`), built by the parser (`Rez/RezParser.yy`). This is the immutable input side: schema AST, expression AST and data tree.

| Member / type | Meaning | File |
|---|---|---|
| `Program::exprs: ExprArena` | Expression AST: all expressions, schema **and** resource bodies | `Rez/Core/Model.h` |
| `Expr` | Flat expression node: kind, args (`ExprId`), int/string payload, op | `Rez/Core/Value.h` |
| `Program::fields: FieldArena` | Schema AST: all schema fields, any nesting | `Rez/Core/Model.h` |
| `Field` | `variant<SimpleField, ArrayField, SwitchField, LabelField, FillField>` | `Rez/Core/Model.h` |
| `Program::fieldChildren` | `IdArena<FieldTag>`: the field lists, one run per list | `Rez/Core/Model.h` |
| `Program::data: DataArena` | Data tree: all parsed resource bodies | `Rez/Core/Model.h` |
| `DataCompound` / `DataToken` | Token list (`Item`, `Comma`, `Semicolon`) preserving separators | `Rez/Core/Model.h` |
| `DataItem` | `Expr`, `Compound`, or `Case` item in a body | `Rez/Core/Model.h` |
| `Program::types` | Schema AST: `map<TypeSpec, TypeDefinition>` | `Rez/Core/Model.h` |
| `TypeDefinition` | Just an `IdList<FieldTag>` into `fieldChildren` | `Rez/Core/Model.h` |
| `TypeSpec` | `(ResType, optional ID)` lookup key | `Rez/TypeSpec.h` |
| `ResSpec` | Resource `(type, id, attrs, name)` | `Rez/ResSpec.h` |

### Per-resource synthesis: `ResourceInstance` (layout tree + symbol graph)

Created inside `compileResource` (`Rez/Core/Compile.cc`), never stored beyond one resource. This is the output side: layout tree, symbol graph and scopes.

| Member / type | Meaning | File |
|---|---|---|
| `program` | Pointer back to the shared `Program` | `Rez/Core/Model.h` |
| `body` | `DataId` of this resource's parsed body | `Rez/Core/Model.h` |
| `syms: SymArena` | Value cells: state, value, incidence-list head | `Rez/Core/Model.h` |
| `Sym` | `{state, value, incidences, loc}` | `Rez/Core/Model.h` |
| `equations: EquationArena` | Immutable relations over syms | `Rez/Core/Model.h` |
| `Equation` | `{operands IdList<SymTag>, EquationData, loc}`; `operands[0]` is the conventional output | `Rez/Core/Model.h` |
| `EquationData` | `variant<CConstant, CBinary, CUnary, CPeek, CFillSize, CAlignSize, CStringSize, CPrefixedStringSize, CScannedStringSize, CDeclaredStringSize, CFieldValue>` | `Rez/Core/Model.h` |
| `incidences: IncidenceArena` | Per-sym singly linked lists of equations | `Rez/Core/Model.h` |
| `operands: IdArena<SymTag>` | The operand runs the equations index | `Rez/Core/Model.h` |
| `scopes: ScopeArena` | `{field, subscript path, array-name→index map}` for each field occurrence | `Rez/Core/Model.h` |
| `nodes: NodeArena` | Layout tree (instance tree) | `Rez/Core/Model.h` |
| `Node` | `{size SymId, start SymId, end SymId, parent, children range, payload}`; sibling boundaries share one symbol | `Rez/Core/Model.h` |
| `childIds` | `IdArena<NodeTag>`: direct child `NodeId`s, one run per parent | `Rez/Core/Model.h` |
| `root`, `rootSize` | Root sequence (declared fields plus the implicit trailing `align byte`) and its size symbol | `Rez/Core/Model.h` |
| `rootPadding` | The implicit trailing `align byte` node (absent with DeRez's `--force-byte-alignment`) | `Rez/Core/Model.h` |
| `rootEnd` | `RootEnd` anchor; the root's end symbol in DeRez | `Rez/Core/Model.h` |
| `labels` | `(name, subscript path) → NodeId` position labels | `Rez/Core/Model.h` |
| `counts` | `(array name, subscript path) → SymId` count symbol | `Rez/Core/Model.h` |

Each expression occurrence is lowered by `lowerExpr` (`Rez/Core/Expr.cc`) into an equation with an explicit operand list. A schema expression is a template reused by every element/resource; each occurrence gets its own symbols. The compiler defers lowering to a second pass so that every label and count exists before an identifier is resolved. Position boundaries are assigned during instantiation, top-down: every instantiate function receives its node's `start` and `end`, and every node emits the same relation, `end = start + size`.

### Layout tree node kinds

`Sequence`, `IntField`, `StringField`, `Label`, `Fill`, `Align`, `Array`, `ArrayElementsHole`, `SwitchHole` — `Rez/Core/Model.h`.

`Sequence` is the only grouping kind. `point`/`rect` values, array elements, and the selected switch case all instantiate as sequences; there are no `Compound`, `Array`, or `Switch` layout nodes. A sequence that is a selected switch case records its `caseIndex`, so the decoder can name the branch. The two hole payloads are DeRez-only; each stores a `FieldId` and nothing else, and a hole's size symbol has no equation until the hole is replaced.

### Algorithms

| Component | Responsibility | File |
|---|---|---|
| `LayoutBuilder` | Schema → layout; nodes, symbols, scopes, boundary assignment, lowering | `Rez/Core/LayoutBuilder.{h,cc}` |
| `DataCompoundLayoutBuilder` | Rez hooks: values, arrays, switches, counts | `Rez/Core/DataCompoundLayoutBuilder.{h,cc}` |
| `Journal` | Undo log for every `ResourceInstance` mutation; internal checkpoint stack; `checkpoint()`/`rollback()`; collects equations that need re-evaluation and runtime dependencies | `Rez/Core/Journal.{h,cc}` |
| Move search | DeRez driver search: scans the layout for choice descriptors, applies safe choices as a batch, branches on one choice at a time, checkpoints and rolls back | `Rez/Core/Decompile.cc` |
| `Cursor` | Walks `DataToken` lists, handles element grouping | `Rez/Core/DataCompoundLayoutBuilder.{h,cc}` |
| `GraphEvaluator` | Equation worklist (`apply`), per-kind `tryEvaluate` overloads over operand-value spans, positions/sizes, string preparation; `CPeek` via `BitSource`, recording the sym that blocked a read | `Rez/Core/GraphEval.cc` |
| `Materializer` | Checks limits, emits bits, verifies the written size | `Rez/Core/Compile.cc` |
| `BitWriter` | MSB-first output with random reads for peeks | `Rez/Core/Bits.cc` |
| `lowerExpr` | Turns each `Expr` occurrence into an equation | `Rez/Core/Expr.cc` |
| `compileResource` | Creates `ResourceInstance`, builds, lowers, checks, emits | `Rez/Core/Compile.{h,cc}` |
| `RezWorld` | Owns `Program` + parser builder stacks; turns parsed resources into `Resource`s | `Rez/RezWorld.{h,cc}` |

### Flow

1. `RezLexer` → `RezParser` → `RezWorld` fills `Program`: the schema AST (`fields`, `fieldChildren`, `types`), the expression AST (`exprs`) and the data tree (`data`).
2. `RezWorld::addResource` → `compileResource(program, type, body)`.
3. `LayoutBuilder` builds `ResourceInstance::nodes` / `syms` / `scopes` / `childIds`, adds the structural equations, and then lowers the recorded expressions into equations. Rez's `DataCompoundLayoutBuilder` supplies values, array elements and switch cases; DeRez's plain `LayoutBuilder` leaves array tails and switches as holes. DeRez then resolves switch holes and array tails by a journaled search before decoding. Every mutation goes through `Journal`; Rez never checkpoints, but DeRez does.
4. The driver calls `GraphEvaluator::apply(journal.takePendingEquations())` to propagate values to a fixpoint; `Materializer` then reads `rootSize`, checks the 16 MB limit, and emits bytes.
5. `RezWorld` puts the bytes into `Resources` (`ResourceFork.h`).

The one place to start reading is `Rez/Core/Model.h`; the one place to follow behavior is `Rez/Core/LayoutBuilder.cc` (instantiation and boundary assignment) together with `Rez/Core/DataCompoundLayoutBuilder.cc` (Rez's data hooks), `Rez/Core/Expr.cc` (`lowerExpr`), and `Rez/Core/GraphEval.cc` (`GraphEvaluator::evaluateEquation` and the `tryEvaluate` overloads).
