Rez Resource Compiler
=====================

A reimplementation of the classic Rez resource compiler.


Known Bugs & Limitations
-----------------

* `$ABCD` alternate syntax for hex numbers is not supported
* hex strings not supported
* Other than in Apple Rez, the preprocessor is case sensitive.

Data structures by role
-----------------------

All core types are in `namespace rez`.

### Identity and storage

| Type | Meaning | File |
|---|---|---|
| `Id<Tag>` | Typed, non-interconvertible handle (index) | `Rez/Core/Id.h` |
| `Arena<Tag,T>` | Append-only storage; `add`/`reserve`/`set`/`operator[](Id)` | `Rez/Core/Id.h` |
| `ExprId`, `FieldId`, `DataId`, `SymId`, `NodeId`, `ScopeId` | Per-kind handles; `noExpr`, `noField`, … mean invalid | `Rez/Core/Value.h` |
| `Range<IdT>` | Contiguous range of item IDs; **only used by a unit test now** — not for child lists | `Rez/Core/Id.h` |
| `FieldRange` | `{first,count}` into `Program::fieldChildren` | `Rez/Core/Model.h` |

### Parsed, shared data (`Program`)

Owned by `RezWorld` (`Rez/RezWorld.h`), built by the parser (`Rez/RezParser.yy`).

| Member / type | Meaning | File |
|---|---|---|
| `Program::exprs: ExprArena` | All AST expressions, schema **and** resource bodies | `Rez/Core/Model.h` |
| `Expr` | Flat expression node: kind, args (`ExprId`), int/string payload, op | `Rez/Core/Value.h` |
| `Program::fields: FieldArena` | All schema fields, any nesting | `Rez/Core/Model.h` |
| `Field` | `variant<SimpleField, ArrayField, SwitchField, LabelField, FillField>` | `Rez/Core/Model.h` |
| `Program::fieldChildren` | Direct field IDs, grouped per field list | `Rez/Core/Model.h` |
| `Program::data: DataArena` | All parsed resource bodies | `Rez/Core/Model.h` |
| `DataCompound` / `DataToken` | Token list (`Item`, `Comma`, `Semicolon`) preserving separators | `Rez/Core/Model.h` |
| `DataItem` | `Expr`, `Compound`, or `Case` item in a body | `Rez/Core/Model.h` |
| `Program::types` | `map<TypeSpec, TypeDefinition>` | `Rez/Core/Model.h` |
| `TypeDefinition` | Just a `FieldRange` into `fieldChildren` | `Rez/Core/Model.h` |
| `TypeSpec` | `(ResType, optional ID)` lookup key | `Rez/TypeSpec.h` |
| `ResSpec` | Resource `(type, id, attrs, name)` | `Rez/ResSpec.h` |

### Per-resource compile state (`ResourceInstance`)

Created inside `compileResource` (`Rez/Core/Compile.cc`), never stored beyond one resource.

| Member / type | Meaning | File |
|---|---|---|
| `program` | Pointer back to the shared `Program` | `Rez/Core/Model.h` |
| `body` | `DataId` of this resource's parsed body | `Rez/Core/Model.h` |
| `syms: SymArena` | Lazy dependency graph nodes | `Rez/Core/Model.h` |
| `Sym` | `{state, value, Computation, loc}` | `Rez/Core/Model.h` |
| `Computation` | `variant<CConstant, CEvalExpr, CBinary, CUnary, CStart, CPeek, CSum, CFillSize, CAlignSize, CStringSize>` | `Rez/Core/Model.h` |
| `scopes: ScopeArena` | `{field, subscript path, array-name→index map}` for each field occurrence | `Rez/Core/Model.h` |
| `nodes: NodeArena` | Instantiated layout tree | `Rez/Core/Model.h` |
| `Node` | `{kind, size SymId, start SymId, parent, index, child range, field Syms}` | `Rez/Core/Model.h` |
| `childIds` | Direct child `NodeId`s, grouped per parent | `Rez/Core/Model.h` |
| `root`, `rootSize` | Root sequence and its size symbol | `Rez/Core/Model.h` |
| `labels` | `(name, subscript path) → NodeId` position labels | `Rez/Core/Model.h` |
| `counts` | `(array name, subscript path) → element count` | `Rez/Core/Model.h` |
| `arrayConstraints` | Declared-count checks evaluated after instantiation | `Rez/Core/Model.h` |

`CEvalExpr { ExprId, ScopeId }` is the bridge: `ExprId` points into the shared `Program::exprs`; `ScopeId` points at this resource's scope. A schema expression is a template reused by every element/resource; each occurrence gets its own `Sym`.

### Layout node kinds

`Sequence`, `IntField`, `Compound`, `StringField`, `Array`, `Switch`, `Label`, `Fill`, `Align` — `Rez/Core/Model.h`.

### Algorithms

| Component | Responsibility | File |
|---|---|---|
| `Compiler` | Schema × data → layout; registers labels/counts; no passes | `Rez/Core/Compile.cc` |
| `Cursor` | Walks `DataToken` lists, handles element grouping | `Rez/Core/Compile.cc` |
| `Evaluator` | Forces syms, evaluates `ExprId`s, computes positions/sizes, peeks, emits bits | `Rez/Core/Compile.cc` |
| `BitWriter` | MSB-first output with random reads for peeks | `Rez/Core/Compile.cc` |
| `compileResource` | Creates `ResourceInstance`, instantiates, checks, emits | `Rez/Core/Compile.{h,cc}` |
| `RezWorld` | Owns `Program` + parser builder stacks; turns parsed resources into `Resource`s | `Rez/RezWorld.{h,cc}` |

### Flow

1. `RezLexer` → `RezParser` → `RezWorld` fills `Program` (`exprs`, `fields`, `fieldChildren`, `data`, `types`).
2. `RezWorld::addResource` → `compileResource(program, type, body)`.
3. `Compiler` builds `ResourceInstance::nodes` / `syms` / `scopes` / `childIds`.
4. `Evaluator` forces `rootSize`, checks array counts and the 16 MB limit, then emits bytes.
5. `RezWorld` puts the bytes into `Resources` (`ResourceFork.h`).

The one place to start reading is `Rez/Core/Model.h`; the one place to follow behavior is `Rez/Core/Compile.cc` (`Compiler::instantiate*`, `Evaluator::compute/evalExpr/emitNode`).
