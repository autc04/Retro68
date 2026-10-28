# Rez / DeRez / Rizz implementation plan

Date: 2026-10-19
Status: living plan. As-built history is preserved; future steps describe the
intermediate states we intend to pass through.

Companion documents:

- [Rez language notes](2026-10-18-rez-language-notes.md)
- [Rez / DeRez / Rizz architecture](2026-10-19-rez-derez-architecture.md)

## Purpose and conventions

This document records:

- what was planned,
- what was actually built,
- where the implementation diverged from the plan,
- what is planned next,
- what is explicitly deferred or unplanned.

It does not retroactively rewrite history. If a step as built does not match
its original purpose, the divergence is recorded here and new steps are added
to course-correct.

Naming:

- **Milestone 0** and **Milestone 1** are the historical steps from the original
  combined notes.
- **Current plan Step 1/2a-i/2a-ii/2b/3** is the agreed DeRez plan; Step
  2a-ii is postponed.

Status values:

- **Done** — implemented and validated.
- **Planned** — agreed scope, not started.
- **Deferred** — known feature work, no detailed plan yet.
- **Unplanned** — explicitly outside the current plan; needs a future design.

## Status at a glance

| Item | Status | Notes |
|---|---|---|
| Milestone 0: data-only DeRez | Done | `Rez/DeRez.cc`, `DeRezRoundTrip` |
| Milestone 1: symbolic core + Rez port | Done | Legacy two-pass engine removed |
| Current plan Step 1: type-file environment and DeRez mode | Done | 68/81 RIncludes at completion; see divergence |
| Step 1b: RIncludes parse coverage | Done | 80/80 type headers; `SIOW.r` exempt |
| Current plan Step 2a-i: formatting core + DeRez output printer | Done | `Rez/Format.{h,cc}` |
| Current plan Step 2a-ii: `Rizz` source formatter | Postponed | Needs a lossless token/trivia layer |
| Current plan Step 2b: decoder infrastructure and oracle | Done | Minimal scalar/fill/align decoder |
| Current plan Step 2c: kind-specific Node payloads | Done | No Hole payloads yet |
| Current plan Step 3: special-case decoder | Done | Fixed-size typed decoding; `data` fallback |
| Current plan Step 4: shared expression evaluator | Done | One evaluator for Rez and DeRez |
| Current plan Step 5: lower expressions into the symbol graph | Done | No AST evaluator; expressions lower into the graph |
| Current plan Step 6: layout-first DeRez driver | Done | Fixed-size straight-line through the layout tree; no search |
| Current plan Step 6b: id-list arenas | Done | `IdArena`/`IdList` replace `FieldRange` and raw child ranges |
| Current plan Step 7: syms as values, equations as objects | Done | Bipartite Sym/Equation graph; forward-only `tryEvaluate` |
| Current plan Step 8: shared boundaries, arithmetic positions | Done | Five position-specific kinds deleted; one equation per field |
| Current plan Step 9: one layout builder with data hooks | Done | `LayoutBuilder` + `DataCompoundLayoutBuilder` |
| Current plan Step 10: propagation-based evaluation | Done | Worklist; `force` is a query |
| Current plan Step 11: three string-size cases + Rez width fallback | Done | Declared vs content vs none; ppat works again |
| Current plan Step 12: structural equations in the builder | Done | Boundaries are parameters; no post-pass |
| Current plan Step 13: equations are the work item | Done | Per-kind `tryEvaluate` over operand spans; errors belong to equations |
| Current plan Step 14: schema-value check equations in DeRez | Done | Value sym also defined by a field peek; refined by Step 15 |
| Current plan Step 15: bit-faithful field-value equations | Done | `CFieldValue` fold/unfold; a mismatch fails propagation |
| Current plan Step 16: the applier checks derived values | Done | Bodies derive; one comparison point; inversion is next |
| Current plan Step 17: Add/Sub and unary inversion | Done | Length fields can determine later labels and sizes |
| Current plan Step 18: multiplication inversion | Done | Exact products; derivation only, no-overflow assumption |
| Current plan Step 19: string prefixes and warnings | Done | Logical prefix, cstring terminators, Apple-style warnings |
| Current plan Step 20: string fields in typed DeRez output | Done | String/hex literals; unblocks all string decoding |
| Current plan Step 21: declared-width pstring/wstring decoding | Done | Prefix read and clamp; no new equation needed |
| Current plan Step 22: prefix-derived pstring/wstring sizes | Done | Undeclared pstrings/wstrings decode in DeRez |
| Current plan Step 23: cstring decoding | Done | Declared width strips trailing NULs; undeclared scans to the first NUL |
| Current plan Step 24: division inversion | Done | The dividend follows from an exact product; the divisor never does |
| Current plan Step 25: `--force-byte-alignment` | Done | Defer right-anchoring through the implicit trailing align |
| Current plan Step 26: switch moves and the search loop | Done | All cases tried; the key constant picks the branch |
| General typed DeRez beyond Step 6 | Unplanned | Search, symbolic indices, solver, full corpus |
| Deferred language features | Deferred | Feature work, not architecture |

## Milestone 0: data-only DeRez (as built)

### Original purpose

The first deliverable was DeRez scaffolding that only emits `data` statements
and round-trips byte-for-byte. It was intentionally independent of the Rez
rewrite and provided:

- an end-to-end DeRez harness,
- a golden-test generator,
- a permanent fallback for every later typed case.

### What was built

Implemented in `Rez/DeRez.cc`:

- `DeRez [options] resource-file` reads through `ResourceFile`
  (autodetection of raw resource forks, AppleSingle/AppleDouble, MacBinary,
  etc.) and writes to stdout or `-o file`.
- Output is one
  `data 'TYPE' (id [, "name"] [, attrs]) { $"..." };` per resource.
- Long data is split into 16-byte hex lines; empty data is `{ }`.
- Resource names are escaped (`"`, backslash, control/high-bit bytes use
  `\0xXX`), so arbitrary Pascal-string names round-trip.
- Attributes decode to keywords where possible: `sysheap`, `purgeable`,
  `locked`, `protected`, `preload`, `changed`. Remaining bits (reserved
  0x01/0x80) are emitted as a numeric literal OR-ed with the keywords
  (e.g. `purgeable, 0x81`). Zero bits are omitted.
- Type codes print as character literals when all four bytes are printable
  ASCII, otherwise as a numeric literal (e.g. `0x80000001`).

Two parser extensions were needed for the round-trip contract:

- `res_type` accepts `INTLIT` as well as `CHARLIT`, so numeric type codes can
  be recompiled.
- `resource_attributes` accepts `INTLIT`, OR-ing the value into the attribute
  byte, so numeric attributes can be recompiled.

### Validation

- `Rez/Test/DeRezRoundTrip.cmake` (CTest `DeRezRoundTrip`) compiles
  `Rez/Test/DeRezRoundTrip.r`, DeRezzes it, recompiles the output, DeRezzes
  again, and compares the two texts.
- The fixture covers printable/numeric type codes, high-bit type codes, names
  with quotes/backslashes/high-bit bytes, numeric attributes including 0x81,
  empty data, and a negative ID.
- Manual round-trips succeeded for the built `dialog.r.rsrc.bin`, `WDEF`,
  `wdefshell.r`, `LauncherIcon.r`, and `HelloWorld.APPL` resources.

### Divergences and notes

- No architectural divergence: the step was built as a data-only vertical
  slice.
- Apple compatibility notes from differential testing:
  - Apple Rez accepts the standard attribute keywords and numeric-only
    attributes.
  - Apple Rez rejects the `changed` keyword (although Apple DeRez displays it).
  - Apple Rez does not accept a numeric attribute mixed with keywords.
  - Our Rez accepts both forms, so the round-trip contract is unaffected.
    The output is still useful for differential testing of common attributes,
    but resources with `changed`/reserved bits may not recompile with Apple Rez.
- Deliberately not implemented at this point: typed decompilation, type
  files, and data-fork output. Resource-filtering options are not planned;
  Apple CLI compatibility is a non-goal.

## Milestone 1: symbolic core and Rez port (as built)

### Original plan

The written sub-step plan was:

1. **Core primitives.** Tagged IDs, arenas, ranges, source locations.
2. **Values, expressions, symbols.** `Value`, flat `Expr` arena, `Sym` /
   `SymState`, data-driven `Computation`, `force()` with dependency stack and
   cycle reporting. Settle the evaluation/error model here.
3. **New schema AST.** Flat `Field` variant plus `FieldRange`; parser emits
   it. Fold in parser prerequisites (`cstring`, operators, keywords as
   identifiers).
4. **Resource data tree and element grouping.** Preserve separators; group
   items into array elements including `{,}`, `{;}`, all-constant and
   variable-arity elements.
5. **Layout tree and anchors.** `Node` with only `size`; positions derived
   from anchors; `startOf()`/`sizeOf()`; `RootStart`/`RootEnd`. Validate on
   FONT, EVIL, and EVI2.
6. **Rez instantiation.** Schema x data -> layout; labels, align/fill, forward
   `$$CountOf`, nested array indices.
7. **Materialization and new Rez driver.** Force sizes, bit writer, symbolic
   peek provider, 16 MB and zero-width guards.
8. **Flip default and delete the old engine.**

The new pipeline was to stay behind a switch until the corpus matched, so
intermediate commits remained green.

### What was built

Step 1 is implemented. The symbolic compiler is the only Rez backend; the
legacy two-pass compiler (`ResourceCompiler`, the `compile()` methods on schema
nodes, and the old expression evaluators) has been removed.

New core files:

- `Rez/Core/Id.h` — tagged IDs and append-only arenas.
- `Rez/Core/Value.h` — `Value`, flat expression arena, `EvalError`.
- `Rez/Core/Model.h` — schema/data arenas, `Program`, `TypeDefinition`,
  `FieldRange`, `Sym`/`Computation`, layout `Node`, `ResourceInstance`.
- `Rez/Core/Compile.{h,cc}` — instantiation, lazy evaluator, position/size
  derivation, emission.
- `Rez/TypeSpec.h` — type-definition lookup key.

What is covered:

- The parser emits `ExprId`, `FieldId`, and `DataId` directly. The old
  polymorphic AST and the conversion layer are gone.
- Type definitions and expression ASTs live in the shared `Program`;
  `Sym`/`Scope`/`Node` and the per-resource `childIds` live in
  `ResourceInstance`.
- Every unknown is a `Sym` with a data-defined `Computation`; forcing is lazy
  and cycle-checked.
- Layout nodes store only `size`; `start` is a memoized `CStart` term computed
  as `start(parent) + prefix sum of earlier siblings`.
- Forward `$$CountOf` (EVIL) and forward label references (EVI2) resolve
  correctly and consistently. The same label can no longer take two values in
  one resource.
- All-constant array elements take their count from separators
  (`{}`/`{,}`/`{;}`/`{;;}`), and the parser preserves comma/semicolon order.
- Self-referential string lengths (the `ppat` idiom) detect the cycle and fall
  back to the supplied content length, matching Apple Rez.
- The 16 MB resource-size limit and zero-width writes are guarded.

Validation performed:

- `RezUnitTests`, `DeRezRoundTrip`, `Issue250`, and `SymbolicRegressions` pass.
  `Issue250` checks the FONT fixture: the symbolic core computes
  `Offset = 192`, while the old compiler produced 48.
- Before deleting the legacy engine, `Samples/Dialog`,
  `Samples/SharedLibrary`, `Samples/WDEF/wdefshell`,
  `LaunchAPPL/Server/LaunchAPPLServer`, and
  `LaunchAPPL/Server/LauncherIcon` were compiled with both backends and the
  resource forks compared byte-for-byte; all matched.
  `Samples/WDEF/wdef` and `Samples/SystemExtension` were also checked by hand
  against the legacy output.
- After installing the new binaries into `build/toolchain`, the
  `Retro68APPL.r` application template was compiled with `--copy`/`--data`
  exactly as `add_application` does. Its resource fork is byte-identical to
  the existing HelloWorld application resource fork (verified through DeRez).

### Divergences and decisions recorded at build time

These were the formerly open design gaps; they were settled during Step 1.

- **Error model**: evaluation uses exceptions (`EvalError`, and `CycleError`
  carrying the offending symbol chain). Structural failures abort the current
  resource; diagnostics go through the existing sink. Array-count mismatches
  are reported and compilation continues. Cycles reset the symbols they touch
  to `Unknown` so a local fallback (self-referential string lengths) can
  retry.
- **`Computation` shape**: the variant contains `CConstant`, `CEvalExpr`,
  `CBinary`, `CUnary`, `CStart`, `CPeek`, `CSum`, `CFillSize`, `CAlignSize`,
  and `CStringSize`. Label and `$$CountOf` references are resolved by
  `evalExpr()` with the current `Scope`; they do not need separate symbols.
- **Position API**: `Node` stores only `size` and a memoized `start` symbol.
  `CStart` computes `start(parent) + prefix sum` and the root is anchored at
  zero. This was validated on FONT, EVIL, and EVI2.
- **Element grouping**: consecutive values fill one element until its
  value-consuming slots are satisfied; commas and semicolons then delimit
  elements. Zero-slot (all-constant) elements count delimiters directly. The
  documented `{}`/`{,}`/`{;}`/`{;;}` cases pass.

Deviation from the written sub-step ordering:

- The parser was switched to emit the core arenas directly, and the earlier
  conversion adapter was removed. This was a change in sequencing, not in
  target design.
- The arena shapes were corrected during that switch:
  - direct children live in an ID-list arena,
  - parsed schema and data expressions share the `Program` expression arena,
  - `FieldRange` indexes `Program::fieldChildren`, not the field arena.
- No deviation remains in the final ordering.

### Known limitations carried forward

These are not Step 1 regressions; they are known gaps to address in future
steps:

- DeRez is still data-only; typed decompilation is the next milestone.
- The parser does not yet understand `cstring`, the comparison/logical
  operators, `%`, or the full escape set. None is needed by the current
  corpus.
- `$$ArrayIndex` ignores an explicit subscript argument; `$$CountOf` accepts
  subscripts.
- Resource IDs/names are still evaluated at parse time.
- Diagnostics from included files report the main file name with the included
  file's line number, because the lexer's `curFile` string is overwritten for
  each token while locations keep a pointer to it. This is a pre-existing
  diagnostic bug, not a compiler bug.

## Current plan

The current plan is complete: Steps 1-4 are implemented. Step 2a was split;
2a-i is done and 2a-ii (`Rizz`) is postponed.

### Step 1: type-file environment and DeRez mode

**Status: Done (2026-10-19).**

#### Goal

Let DeRez reuse the Rez front end to load type definitions without compiling
unrelated resources.

#### Intermediate state

`DeRez` still emits only `data` statements, but it can parse type files and
build a `Program` containing schemas. No typed decoding exists yet.

#### Work

- Extend the CLI to accept type files:
  `DeRez [options] resource-file [type-file...]`.
- Add the basic options:
  - `-I path` for include paths,
  - `-D define` for preprocessor definitions,
  - `-o file` for output,
  - `--verbose`.
- Omitting type files means data-only output. No `--data-only` option is
  needed.
- Add a "parse types only" mode to `RezWorld` / the parser: type definitions
  are recorded in `Program`; `resource` statements are ignored or
  validated but not compiled.
- Add a lexer/preprocessor mode for DeRez (`DeRez=1`, `Rez=0`).
- Link the `DeRez` executable against `RezLib` in `Rez/CMakeLists.txt`.

#### As built

- `RezLexer` has a `Mode` (`Rez` / `DeRez`). DeRez mode defines
  `DeRez=1`, `Rez=0` and the lower-case spellings `derez=1`, `rez=0`; Rez
  mode defines the corresponding zero/one values. Defining both spellings
  makes `#if derez` work even though Boost.Wave macro names are case-sensitive.
- `RezWorld::typesOnly` makes `addResource` and `addData` return immediately.
  Type definitions are still recorded, so a type file may contain resource
  statements (including resources with undefined types) without compiling
  them.
- `DeRez [options] resource-file [type-file...]` accepts `-I`, `-D`, `-o`,
  and `--verbose`. If no type files are given, DeRez emits data-only output.
- `DeRez` now links against `RezLib`.
- New regression test `Rez/Test/DeRezStep1.cmake` (CTest name `DeRezStep1`)
  covers DeRez-mode preprocessing, types-only parsing, `-D`, and `-I`.
- An earlier implementation of this step also added `--data-only`, `--only`,
  `--skip`, and Apple-style single-dash aliases. These were removed because
  Apple command-line compatibility is a non-goal. See the divergence log.

#### Validation (original)

- Universal RIncludes parse cleanly.
- Parsing type files has no resource-compilation side effects.
- The existing data-only `DeRezRoundTrip` test still passes.

#### Validation as built

- The `DeRezStep1` test passes, as do all existing Rez tests.
- Parsing type files has no resource-compilation side effects; the fixture
  deliberately contains a resource whose type is undefined.
- `DeRezRoundTrip` still passes byte-for-byte.
- **Divergence:** the universal RIncludes do not all parse cleanly: **68 of
  81** parse. The 13 failures are the parser limitations already known from
  Milestone 1:
  - `Components.r` and its includers (`ApplicationServices.r`, `Carbon.r`,
    `CoreServices.r`, `ImageCodec.r`, `QuickTime.r`), `Cmdo.r`, and
    `QTStreamingComponents.r`: `cstring` is not supported;
  - `CommResources.r` and `OSUtils.r`: keywords used as identifiers;
  - `Pict.r` and `PictUtils.r`: `$$PackedSize` is not parsed;
  - `SIOW.r`: includes a missing `SIOW.h` and also reports a non-constant
    expression.

  This did not block Step 1's purpose (DeRez can load supported type files),
  but it was a divergence from the written validation. Step 1b has since
  raised coverage to 80/80.

#### Step 1b: RIncludes parse coverage (done)

**Status: Done (2026-10-19).**

Raise RIncludes parser coverage from 68/81 to **80/80 type-declaration
headers** before typed DeRez relies on those types.

`SIOW.r` is deliberately exempt. It is not a type declaration header; it
defines concrete resources for an Apple library that Retro68 does not support.
Because the original Universal Interfaces package is used as-is, the file
cannot be removed. The coverage test names it in an exemption list with that
reason rather than silently skipping arbitrary failures.

##### As built

- Added the `cstring` token and `SimpleType::CString` grammar path. The
  compiler already had the cstring size/termination logic; the parser now
  reaches it.
- Added context-sensitive identifier handling:
  - an `identifier` nonterminal for names that may collide with keywords;
  - a broader `case_tag` nonterminal for switch/case tags such as `Read`,
    `long`, and `string`;
  - Boost.Wave's textual alternative-operator tokens (`and`, `or`, `not`,
    `xor`, `bitand`, `bitor`, `compl`) are treated as ordinary identifiers.
- Added `$$PackedSize` parsing as an expression with three arguments. Rez
  evaluation fails with an explicit "only supported when decompiling" error;
  the DeRez implementation remains future work.
- Added relational operators `<`, `<=`, `>`, `>=` and modulo `%`, including
  `BinOp`/evaluator support.
- Added `Rez/Test/RIncludesParse.cmake` (CTest `RIncludesParse`), which parses
  every RIncludes file except `SIOW.r`.
- Added `Rez/Test/Step1b.r` and `Rez/Test/Step1b.cmake` (CTest `Step1b`),
  covering cstring byte semantics, relational/modulo evaluation, and keyword
  identifiers.

##### Validation

- `RIncludesParse` passes **80/80**.
- `Step1b` passes.
- The full host suite passes 7/7.
- `SIOW.r` remains untested by design; it is not part of the type-header
  corpus and is not special-cased in the parser.

### Step 2a-i: formatting core and DeRez output printer

**Status: Done (2026-10-19).**

#### Goal

Build the shared document/layout primitives and the printer DeRez needs for its
generated data tree.

#### Intermediate state

DeRez can render decoded data through the shared formatter instead of ad-hoc
printing. There is no source formatter, no comment preservation, and no
preprocessor handling yet.

#### Work

- Add a shared formatting module, e.g. `Rez/Format.{h,cc}`, with the
  document/layout primitives. The primitive set, tab/space indentation model,
  and alignment rules are specified in the architecture document's
  `Document/layout primitives` section.
- Add a printer from the `resource`/`data` data tree to canonical Rez text.
- Keep the printer independent of the lossless source layer. DeRez must not
  depend on comment/directive preservation.
- Use the same primitives later for Rizz; do not build a second formatting
  engine.

#### As built

- Added `Rez/Format.{h,cc}` with the document algebra from the architecture's
  `Document/layout primitives` section:
  - `Text`, `Line`, `SoftLine`, `HardLine`, `Indent`, `Align`, `Group`, and
    `IfBreak`;
  - tab-based and space-based indentation, with `indent` meaning exactly one
    level;
  - alignment using full indentation units plus the remainder spaces.
- Moved DeRez's value spelling and resource printing out of `Rez/DeRez.cc`:
  - type codes, string escaping, attributes, and hex data are formatted by the
    shared module;
  - DeRez now emits one canonical `data` statement per resource through
    `formatDataResource`.
- Added `Rez/Test/FormatTests.cc` (CTest `RezFormatTests`) covering tab/space
  indentation, alignment, group fitting/breaking, and exact data-resource
  output.
- Kept the printer independent of any lossless source layer; DeRez does not
  depend on comments or directives.

#### Validation

- **Round-trip**: generated text recompiles with Rez to byte-identical
  resources. `DeRezRoundTrip` still passes.
- **Idempotence**: the data round-trip test re-DeRezzes the generated text and
  compares it with the first pass.
- `RezFormatTests` passes.
- The document primitives have focused unit tests for tab and space
  indentation, one-level `indent`, alignment, grouping, and line breaking.

### Step 2a-ii: `Rizz` source formatter (postponed)

**Status: postponed.** This step is not part of the current milestone. DeRez
does not depend on it; it is kept separate so that source-formatting fidelity
does not block the decoder.

#### Goal

A standalone, independently useful Rez source formatter.

#### Shape

Rizz needs a lossless layer over raw source. It cannot use `RezLexer` or the
preprocessed token stream, because those lose comments, directive text, macro
calls, literal spelling, and identifier case.

- Add a lossless token/trivia layer: exact token text, comments,
  preprocessor directives, whitespace, and newlines.
- Preserve comments and `#include` / `#define` / `#if` directives.
- Normalize indentation, spacing, braces, commas/semicolons, and line breaks.
- Leave literals and semantics untouched.
- Feed the same document/layout primitives built in 2a-i; do not duplicate the
  formatting rules. The algebra and indentation/alignment semantics are in the
  architecture document's `Document/layout primitives` section; Rizz adds only
  the lossless layer and any `Raw`/`LineSuffix` extensions it needs.

#### Validation when resumed

- **Idempotence**: `Rizz(Rizz(x)) == Rizz(x)`.
- **Semantic equivalence**: parsing/recompiling before and after formatting
  produces identical resources for supported files.
- **Token equivalence**: non-trivia tokens are unchanged for files the parser
  cannot handle.
- **Preservation**: comments and directives survive, including `#if` blocks.
- **Golden tests** for representative type definitions and resource bodies.
- Optional CI mode: `Rizz --check file.r` verifies canonical formatting.

### Step 2b: decoder infrastructure and round-trip oracle

**Status: Done (2026-10-19).**

#### Goal

Build the shared machinery every decoder implementation will use.

#### Intermediate state

The decoder can be exercised on synthetic or trivial schemas, but typed output
is not yet enabled for the corpus. The `data` fallback remains the only
production path.

#### Work

- Add `Rez/Core/Decompile.{h,cc}` with:
  - a bounds-checked, MSB-first `BitReader`;
  - a `DeRezContext` carrying the current bit position, scope, labels,
    diagnostics, and resource-size limits;
  - `decodeResource(program, typeDefinition, bytes) -> DecodeResult`.
- Have the decoder produce a data tree that can be:
  - rendered by the shared formatting backend from Step 2a-i, and
  - passed to `compileResource` for verification.
- Implement the round-trip oracle: compile the generated tree, compare bytes,
  and fall back to `data` on mismatch, exception, or unsupported input.
- Keep the existing data-only emitter as the invariant fallback.

#### As built

- Added `Rez/Core/Decompile.{h,cc}` with:
  - `BitReader` (bounds-checked MSB-first reads, peeks, skips, alignment);
  - `DeRezContext` (program, reader, subscript path, labels, counts, error);
  - `DecodeResult` and `decodeResource`.
- `decodeResource` builds a `DataCompound`, appends it to `Program::data`,
  recompiles it with `compileResource`, and requires byte equality with the
  input. Every failure returns an error and no usable body.
- The infrastructure includes a deliberately small decoder scaffold for
  synthetic tests:
  - boolean, byte, char, integer, longint;
  - bitstrings with a constant width;
  - constant/default fields (skipped);
  - labels (position recording);
  - fill and align.
- Strings, point/rect compounds, arrays, and switches are rejected explicitly.
  Point/rect belongs to Step 3; strings, arrays, and switches belong to later
  decoder work.
- DeRez is not wired to `decodeResource` yet; the data-only path remains the
  production path.
- Added `Rez/Test/DecompileTests.cc` (CTest `RezDecompileTests`) covering
  `BitReader`, scalar decoding, constants, fill/align, trailing bytes,
  unsupported arrays, and round-trip mismatch rejection.

#### Validation

- `RezDecompileTests` passes with synthetic schemas.
- The full host suite passes 9/9.
- The data-only path remains byte-identical.
- Failure paths return `ok == false`; they do not produce partial typed output.

### Step 2c: kind-specific Node payloads (done)

**Status: Done (2026-10-19).**

#### Goal

Move the existing Rez layout tree to the target `Node` shape before adding
holes: common layout fields inline in `Node`, kind-specific data in a payload
variant.

#### As built

- `Node` now contains only the common layout fields:
  `size`, `start`, `parent`, `childFirst`, `childCount`, `loc`, and
  `payload`.
- Added `NodePayload`, a `std::variant` of:
  - `SequenceData`, `CompoundData`, `ArrayData`, `SwitchData`, `LabelData`;
  - `IntFieldData`, `StringFieldData`;
  - `FillData`, `AlignData`.
- `Node` no longer stores `kind`, `simpleType`, `attrs`, `value`, or `width`
  directly. `simpleType`, attributes, width, and value live only in the integer
  and string field payloads.
- `NodeKind nodeKind(const Node&)` derives the kind from the payload.
- `Node` has no default constructor; every node is constructed with an
  explicit payload.
- Hole payloads are deliberately not added yet.
- Existing Rez instantiation, peeking, emission, and dumping were migrated to
  the payload representation without changing output.

#### Validation

- The full host suite passes 9/9.
- Rez resource output is unchanged; `Issue250` and `SymbolicRegressions` still
  pass.
- DeRez data-only output and all Step 1/1b/2a/2b tests still pass.

### Step 3: special-case decoder (vertical slice)

**Status: Done (2026-10-20).**

#### Goal

Validate the whole framework end-to-end with a deliberately restricted decoder.
Step 3 itself is the special case: it handles only a narrow schema subset and
contains no per-type exceptions.

#### Intermediate state

A small set of typed resources decompiles and recompiles byte-identically.
Everything outside the subset falls back to `data`.

#### Representation

Step 3 uses the kind-specific `Node` payload representation delivered by Step
2c: common layout fields are inline in `Node`, and
`FieldsHoleData`/`ElementsHoleData` will be payload alternatives in the same
`NodeArena`. It performs only the left-shrink path for fixed-size schemas.
Right-shrink, `unify`, count-range search, and backtracking remain out of
scope.

#### Supported subset

Strictly left-to-right schemas consisting only of fixed-size fields:

- fixed-width scalars: `boolean`, `byte`, `integer`, `longint`, `char`, and
  `bitstring` with a literal width, including named values and display
  attributes such as `hex`, `literal`, `binary`, and `unsigned`;
- constant/default fields (`= expr`), which are skipped and optionally
  verified;
- `point` and `rect`;
- `fill` with a literal count, and `align`;
- labels.

Every field width must be a literal constant that does not depend on decoded
values. There are no string fields, arrays, or switches in this step.

#### Explicitly out of scope

- all string fields (`pstring`, `wstring`, `cstring`, `string`, `hex string`);
- arrays, including `MENU`'s item array;
- switches;
- widths or counts that are not literal constants;
- `$$CountOf` inversion or equation solving;
- forward labels, anchored peeks, or label-difference equations;
- bounded backtracking or memoized ambiguous decoding;
- `#if derez`, `$$PackedSize`, `$$ResourceSize`, `$$Resource`, `$$Format`;
- Apple DeRez output parity.

Anything outside the supported subset emits `data`.

#### Validation (original)

- At least one real typed resource that fits the supported subset decompiles,
  recompiles byte-identically, and is verified through the oracle.
- Every other resource in the test set falls back to `data` and still
  round-trips byte-identically.
- No type-specific code paths are added to make the fixture pass.

#### As built

- The decoder handles fixed-width scalars (`boolean`, `byte`, `integer`,
  `longint`, `char`), `bitstring` with a literal width up to 32 bits,
  `point` and `rect`, constant fields (skipped), labels, and literal-count
  `fill`/`align`.
- Named values are matched by masked bit pattern, so signed and unsigned
  spellings of the same bits both match, and are emitted as identifiers.
- `point` and `rect` components are emitted as nested compounds.
- Non-byte-aligned schemas accept zero padding in the final byte; any further
  trailing data is rejected.
- Added `formatTypedResource` to the shared formatter. It renders `resource`
  statements and honors the `hex`, `binary`, `literal`, and `unsigned`
  display attributes.
- DeRez looks up the ID-specific type definition first, then the type-wide
  definition, decodes through the oracle, and emits a typed `resource`
  statement on success. Unknown types and decode failures fall back to
  `data`; `-v` reports the fallback reason.
- Strings, arrays, and switches are rejected by the decoder, so those
  resources keep the data fallback.
- Divergence from the original representation plan: Step 3 decodes directly
  into the data tree and does not build a partial LayoutTree or use Hole
  payloads. With fixed-size, strictly left-to-right schemas there is nothing
  to search or backtrack; the round-trip oracle is the safety net. Holes
  remain part of the future general design.

#### Validation as built

- `DeRezStep3` compiles `Step3.r`, decompiles it with `Step3Types.r`, checks
  that the fixed-size resource is typed (including named values, `point`,
  `hex`, `binary`, `literal`, and `unsigned`), checks that the string and
  array resources fall back to `data`, recompiles the output, and re-DeRezes
  it to the same text.
- `RezDecompileTests` covers point/rect, named values, sign extension,
  constant-width bitstrings, string rejection, and typed output.
- The full host suite passed 10/10 at this point.

### Step 4: shared expression evaluator

**Status: Done (2026-10-20).**

#### Goal

Replace the duplicated expression walkers and constant folders with one
`ExprEvaluator`, and move Rez and DeRez onto it.

#### Work

- Add `Rez/Core/Eval.{h,cc}` with:
  - `ExprEvaluator` over `Program`, `ExprId`, and `Scope`;
  - `EvalServices` providers for labels, array counts, and peeks;
  - `UnknownValue` distinct from `EvalError`;
  - shared `applyBinary`, `applyUnary`, `toInt`, `toString`, `literalInt`,
    `resolveNamedValue`, `staticWidth`, and `fieldWidth`.
- Compile: `Evaluator` keeps the symbolic graph but delegates expression
  walking, binary/unary operations, named-value resolution, and peeks to the
  shared evaluator.
- Decompile: replace `constantInt`, `namedValueInt`, `constantBinary`, and
  `fieldWidth` with the shared evaluator; supply label/count/peek providers
  from `DeRezContext`.
- RezWorld: use the shared evaluator with no providers for resource-spec
  constant folding.
- Format: use the shared literal folder and width helper.
- Add focused evaluator tests and keep the existing suites passing.

#### As built

- Added `Core/Eval.{h,cc}`. `ExprEvaluator::eval` implements the full `ExprKind`
  walk. `EvalServices` is a concrete base whose default methods describe
  constant-only evaluation; field-local named values and array indices are
  read from `Program` and `Scope`.
- `UnknownValue` derives from `EvalError`. `CycleError` now derives from
  `UnknownValue`, so a cycle is explicitly an unknown, not an invalid value.
- `Compile.cc` keeps the symbolic graph (`force`, `compute`, node sizes) but
  `CEvalExpr` calls the shared evaluator, `CBinary` calls `applyBinary`, and
  `CUnary` calls `applyUnary`. `Evaluator` implements `EvalServices`
  privately: labels resolve through `startOf`, counts through array nodes, and
  peeks through the symbolic bit reader.
- `Decompile.cc` no longer has `constantInt`, `namedValueInt`,
  `constantBinary`, or its own width mapping. `Decoder` implements
  `EvalServices` privately from `DeRezContext`, and widths, fill counts, and
  named values evaluate through the shared evaluator; peeks read `BitReader`
  directly.
- `RezWorld` resource-spec folding uses the shared evaluator with the default
  constant-only services; an unknown or invalid constant becomes a diagnostic
  there.
- Consequence: DeRez now accepts any evaluable constant width or fill count,
  not just a literal. The fixed-size requirement is unchanged.
- Added `EvalTests` covering arithmetic/concatenation, named values, label,
  count, peek, literal folding, and width helpers.

#### Validation

- `RezEvalTests` passes.
- The full host suite passes 11/11.
- `DeRezStep3`, `SymbolicRegressions`, `Issue250`, and the RIncludes parse
  test are unchanged.

### Step 5: lower expressions into the symbol graph

**Status: Done (2026-10-22).**

#### Goal

Replace the `CEvalExpr` + `ExprEvaluator` + `EvalServices` design with
expression lowering into the `Sym` graph at instantiation time. Every
source-level expression becomes a chain of `Computation` nodes with explicit
`SymId` dependencies. The AST walker disappears; the graph is the only
evaluation representation.

#### Motivation

`CEvalExpr` hides dependencies inside an opaque evaluation. When a field
width is `Label2 - Label1`, the graph sees a single `CEvalExpr` node, not
the `CBinary(Sub, start2, start1)` structure. This blocks DeRez equation
solving and makes the dependency graph less useful for diagnostics and
analysis. Lowering makes every dependency explicit.

#### Sub-steps

##### Step 5a: extract graph evaluation into `Force.{h,cc}`

**Status: Done (2026-10-22).**

Pure refactoring; no behavior change.

- New file `Rez/Core/Force.{h,cc}`: `GraphEvaluator` class with `force`,
  `compute`, `startOf`, `sizeOf`, `computeStart`, `prepareString`,
  `stringPrefixBits`. Takes a `BitSource&` for `CPeek` computations.
- New interface `BitSource` with a single method `readBits(pos, width, loc)`.
  This is the only driver-specific hook that survives lowering; Rez reads
  from the symbolic layout tree, DeRez reads from the concrete buffer.
- `Compile.cc`: `Evaluator` loses graph evaluation methods and gains a
  `GraphEvaluator` member. New `RezBitSource` implements `BitSource` by
  walking the layout tree (the current `readBits`/`findContaining`/
  `readNodeBits` logic). `RezBitSource` and `GraphEvaluator` are mutually
  dependent and use two-phase initialization.
- `Decompile.cc`: unchanged (the straight-line decoder does not use graph
  evaluation).
- `GraphEvaluator` temporarily takes an `EvalServices&` for `CEvalExpr`
  evaluation; this parameter goes away when `CEvalExpr` is removed (Step 5e).
- All 11 host tests pass.

##### Step 5b: add `evalConstExpr` to `Eval.{h,cc}`

**Status: Done (2026-10-22).**

Constant-only expression evaluation for `RezWorld` resource-spec folding
and the DeRez straight-line decoder. Handles `IntLit`, `StringLit`,
`Binary`, `Unary`, field-local named values, `ArrayIndex` (from scope),
and `ReadFile`. Throws `EvalError` on unresolved `Identifier`, `CountOf`,
`Peek`, and `PackedSize`.

This is additive; no existing code changes. `EvalTests` gained a
`constExpr` case covering arithmetic, named values, array indices, and
the rejected label case.

##### Step 5c: add lowering to `Eval.{h,cc}`

**Status: Done (2026-10-22).**

- `PendingExpr { SymId target; ExprId expr; ScopeId scope; }` — a reference
  to an expression that needs lowering, plus the symbol to fill in.
- `lowerExpressions(ResourceInstance&, const std::vector<PendingExpr>&)` —
  the pass-2 entry point.
- `lowerExpr(ResourceInstance&, ExprId, const Scope&) -> Computation` —
  the recursive lowering walk. Creates child symbols via `addSym` and
  returns the root `Computation`.
- Named-value shadowing is resolved at lowering time (the field is known
  from the scope).
- Label references resolve through `inst.labels` to the label node's
  `start` symbol. Count references resolve through `inst.counts`.
- Subscript arguments are evaluated with `evalConstExpr` (refinement of the
  original plan, which proposed a dedicated `IntLit`/`ArrayIndex` helper).
  This accepts any pre-lowering constant and rejects labels, counts, and
  peeks, which is the required invariant.
- Unknown labels are lowering errors, not deferred unknowns.
- `EvalTests` gained `loweringArithmetic`, which checks that a named-value
  expression lowers to an explicit `CBinary` over two constant symbols and
  that an unknown label fails to lower.

##### Step 5d: split `Compiler::build()` into two passes

**Status: Done (2026-10-22).**

- Pass 1 (structure): `instantiateFields` and friends create every node and
  register every label, count, and scope, as before. `Compiler::evalSym`
  became `Compiler::pendingSym`, which allocates a placeholder symbol
  (`CConstant{0}`) and records a `PendingExpr` instead of emitting
  `CEvalExpr`.
- Pass 2 (lowering): `build()` calls `lowerExpressions(inst, pending)` once
  the structure pass is complete.
- The placeholder is never forced because lowering runs before
  `compileResource` forces anything.
- Whole suite passes, including `Issue250`, `SymbolicRegressions`
  (forward `$$CountOf`, forward labels, `$$ArrayIndex`, and the `PPAT`
  label-difference string length), and `DeRezStep3`. Sample resources
  `dialog.r`, `library.r`, and `LauncherIcon.r` also compile unchanged.

##### Step 5e: remove `CEvalExpr`

**Status: Done (2026-10-22).**

- Removed `CEvalExpr` from `Model.h` (struct and variant member) and the
  `CEvalExpr` branch from `GraphEvaluator::compute()`.
- `Compiler::evalSym` was already replaced by `pendingSym` in Step 5d.
- `GraphEvaluator` lost its temporary `EvalServices&` parameter.
- Deviation: `Evaluator` also lost its `EvalServices` inheritance and the
  `label`/`count`/`peek` overrides in this step. They existed solely to
  serve `CEvalExpr`, so keeping them would have left dead code. Step 5f
  therefore covers the `Decoder` only.
- `Rez/README.md` updated: no expression interpreter at evaluation time;
  the `Computation` list and the lowering explanation replace the old
  `CEvalExpr` bridge text.
- All 11 host tests pass.

##### Step 5f: remove `EvalServices` from the DeRez `Decoder`

**Status: Done (2026-10-22).**

- `Decoder` no longer inherits `EvalServices` and no longer holds an
  `ExprEvaluator`. Its `label`, `count`, and `peek` overrides are deleted.
- Fill counts, bitstring widths, and named values evaluate through
  `evalConstExpr`.
- `fieldWidth` is called without a service provider.
- The `Evaluator` side of the original step was done in Step 5e, because
  its `EvalServices` role existed only for `CEvalExpr`.
- Known limitation, accepted for the temporary Step 3 decoder: a width or
  fill count that references an already-decoded label no longer resolves,
  because `evalConstExpr` rejects labels. The general decoder resolves
  these through the symbol graph instead. The current tests and the Step 3
  subset (fixed-size schemas) are unaffected.
- `DeRezContext::counts` is now unread by the straight-line decoder; it is
  kept for the general decoder.
- All 11 host tests pass.

##### Step 5g: update `RezWorld.cc`

**Status: Done (2026-10-22).**

`evaluateConstantInt` and `evaluateConstantString` use `evalConstExpr`
with an empty scope instead of building an `ExprEvaluator` over a default
`EvalServices`. All 11 host tests pass.

##### Step 5h: remove `ExprEvaluator`/`EvalServices` from `Eval.{h,cc}`

**Status: Done (2026-10-22), together with 5i and 5j.**

`EvalServices` and `ExprEvaluator` are deleted. `UnknownValue` remains as
the base of `CycleError`. `applyBinary`, `applyUnary`, `toInt`,
`toString`, `literalInt`, `resolveNamedValue`, `staticWidth`, `fieldWidth`,
`evalConstExpr`, `lowerExpr`, and `lowerExpressions` remain.

##### Step 5i: simplify `fieldWidth`

**Status: Done (2026-10-22), together with 5h and 5j.**

`fieldWidth` lost its `EvalServices*` parameter and evaluates bitstring
widths with `evalConstExpr`. `Format.cc` needed no change (it already used
the three-argument overload).

##### Step 5j: rewrite `EvalTests.cc`

**Status: Done (2026-10-22), together with 5h and 5i.**

The provider-based tests (`namedValues`, `labelProvider`, `peekProvider`,
`countsAndArrayIndex`) are gone. They are replaced by:

- `constExpr` — arithmetic, named values, array indices, and the rejected
  label case;
- `loweringArithmetic` — a named-value expression lowers to an explicit
  `CBinary` over two constant symbols, and an unknown label fails to lower;
- `loweringCountOf` — `$$CountOf` lowers to a constant from the count
  table and `$$ArrayIndex` to a constant from the scope;
- `loweringPeek` — `$$Peek` lowers to `CPeek` with three operand symbols.

`literalAndWidths` and `arithmeticAndConcat` are unchanged.

Steps 5h–5j landed as one commit because the library and the test target
cannot compile while half the removal is in place.

##### Step 5k: build and run all tests

**Status: Done (2026-10-22).**

- Clean rebuild of the whole host tree succeeded with no errors.
- `ctest`: 11/11 pass, including `RezUnitTests`, `RezFormatTests`,
  `RezDecompileTests`, `RezEvalTests`, `DeRezRoundTrip`, `DeRezStep1`,
  `Step1b`, `DeRezStep3`, `RIncludesParse`, `Issue250`, and
  `SymbolicRegressions`.
- Sample resources `Samples/Dialog/dialog.r`,
  `Samples/SharedLibrary/library.r`, and
  `LaunchAPPL/Server/LauncherIcon.r` still compile.

### Step 6: layout-first DeRez driver (done)

#### Goal

Replace the direct Step 3 decoder with the layout-first driver, and get the
fixed-size straight-line subset working through it. The driver must be shaped
for the later search phase, but this phase implements no search.

#### Shape

For each resource:

1. **Instantiate** the type schema into a `ResourceInstance` layout tree.
   Arrays and switches create `ArrayElementsHole`/`SwitchHole` children.
   `rootEnd` is set and `end` symbols are created; end-derived positions are
   not required by this phase.
2. **Attempt to build the data tree** from the layout, the forced symbols, and
   the resource bytes, forcing on demand.
3. **Output and verify** by the round-trip recompile.

There is no separate forcing stage and no search/backtracking yet. A hole, an
`UnknownValue`, or an `EvalError` during the data-tree attempt means the
resource is not accepted and falls back to `data`.

#### In scope

- A schema-only DeRez instantiator, separate from `LayoutBuilder`, reusing
  `lowerExpressions`, `Scope`, and the label/count tables.
- Holes for arrays and switches, created but never resolved in this phase.
- No feature gates: every field gets a node and its size symbol. Constructs
  that remain unknown simply fail at the data-tree attempt; there is no
  per-kind allowlist.
- Data-tree construction from the layout plus the blob, and the final
  recompile/byte check.
- The journal already records every mutation; this phase takes no checkpoints.

#### Out of scope

- Moves, search, backtracking, and the backtracking limit.
- Equation solving beyond what is needed to compute start positions.
- Symbolic `Scope` indices and array elements that are not instantiated.
- A separate forcing/propagation stage. (Settled since: there is none, the
  graph propagates; see Decisions item 17.)
- The design of the data-tree/verification/forcing overlap.
- Constant verification before the final check.
- End-derived positions (`CEnd` exists but is not exercised).

#### Validation

- The existing 11 host tests stay green.
- `DeRezStep3` decodes `FIXD` through the layout driver and keeps `VARI` and
  `ARRY` on the `data` fallback.
- `RezDecompileTests` covers integer, char, constant, fill, alignment,
  point/rect, named values, sign extension, bitstring, string rejection, array
  rejection, trailing bytes, and the round-trip mismatch.
- No per-kind gate: construct rejection comes from the data-tree attempt, not
  from an allowlist.

#### As built

- `Rez/Core/Decompile.cc` contains `LayoutInstantiator` (schema-only tree walk,
  reusing `lowerExpressions`, `Scope`, and the label table) and
  `LayoutDecoder` (schema + layout walk reading at derived starts).
- Every node gets `start` and `end` symbols; `rootEnd` is set. `CEnd` is still
  not forced by the decoder.
- Arrays and switches become `ArrayElementsHole`/`SwitchHole` nodes; the
  data-tree attempt rejects them with a message naming the construct.
- DeRez strings with no value symbol report `UnknownValue` from
  `prepareString`; fixed-width `string[n]` and `char` are read directly from
  the blob.
- `Decompile.h` no longer exposes `DeRezContext`; the journal is used for every
  instantiator and evaluator mutation, without checkpoints.
- All 11 host tests pass.

#### Assumptions to revisit

These are not contradictions, but they rest on assumptions that may not hold
once search and symbolic indices arrive. Do not treat them as settled:

- "Decoding is incremental" means values may be symbolic, not that structure is
  discovered with a cursor.
- "Both `RootStart` and `RootEnd` are known" is true, but end-derived positions
  are not exercised in this phase; do not assume the two-anchor invariant has
  been validated.
- "The first implementation deliberately relies only on the final
  render/compile comparison" was written before the data-tree attempt became
  the acceptor. Whether checks need a separate forcing stage is **settled**:
  there is none, the equation graph and `settle` are the propagation mechanism
  (see "Decisions and constraints").
- `Scope` holds concrete `int32_t` subscripts. A label or count key is built
  from that path, and an explicit subscript (`$$CountOf(A[2])`, `foo[2]`) is
  constant-folded, so a non-constant index is unsupported: `$$CountOf(A[i])`
  with a symbolic `i` cannot be lowered, and `$$ArrayIndex` still lowers to a
  constant from the scope. Back-realized elements would need symbolic path
  components; that gap remains.
- Memoization on (schema node, bit position) is **discarded until further
  notice** (see "Discarded until further notice").
- Anchored reads work: a field's position can come from either anchor. A label
  whose index is not yet known is still unimplemented; symbolic label keys need
  a home before back-realized elements can carry labels.
- The data-tree/verification/forcing overlap, the move-safety classification,
  and the `Normalize` move (detecting zero remaining elements without a stored
  count) were undesigned at the time. All three have since been settled: the
  data-tree attempt is the acceptor, moves are safe or tentative, and "zero
  remaining" is the tail hole's `size == 0`.
- The "fixed-size, align-free" restriction on back moves is a Step 6 scope
  limit, not an architectural constraint.

### Step 6b: id-list arenas (done)

#### Goal

Give lists of IDs one name, one representation, and one place to live, so
that no ad-hoc `{first,count}` struct survives and so that Step 7's operand
lists have a home. Purely mechanical: no behaviour changes.

#### Shape

```cpp
// An arena whose elements are Ids. The tag names the list; the element type
// names what the list holds.
template<class Tag> struct IdArenaTag;
template<class Tag> using IdArena = Arena<IdArenaTag<Tag>, Id<Tag>>;
template<class Tag> using IdList  = Range<Id<IdArenaTag<Tag>>>;
```

- `Range<IdT>` stays the primitive: a contiguous range of IDs in one arena.
  It is not indexable on its own; the owning arena turns a slot into a value.
  Every `Range` in the model is an `IdList`.
- `Arena::addRange(std::span<const T>)` returns `Range<IdType>`. This is the
  only new arena method.
- `Program::fieldChildren` becomes `IdArena<FieldTag>`; `ArrayField::fields`,
  `SwitchCase::fields`, and `TypeDefinition::fields` become
  `IdList<FieldTag>`; `FieldRange` is deleted.
- `ResourceInstance::childIds` becomes `IdArena<NodeTag>`; `Node::childFirst`
  and `childCount` become `IdList<NodeTag> children`.

#### Out of scope

- Operand lists; they arrive with Step 7.
- The journal's `ChildIds` allocation entry is unchanged; `fieldChildren`
  lives in `Program` and is never journaled.

#### Validation

- All 11 host tests pass.
- Decoded and compiled bytes are unchanged by construction.

#### As built

`Arena::addRange` returns the run, and `Journal::addChildIds` records one
allocation for a whole child list, so `addChildId` disappeared. `Node` stores
`IdList<NodeTag> children` instead of `childFirst`/`childCount`, and `Program`
and `ResourceInstance` hold `IdArena<FieldTag>` and `IdArena<NodeTag>`. The
journal's `ChildIds` entry now undoes with `truncate`. All 11 host tests pass.

### Step 7: syms as values, equations as objects (done)

#### Goal

Make `Sym` a value cell and equations first-class objects: a bipartite graph of
syms and equations with journal rollback. This is the data-structure half of
the future solver. It adds no solving power: every equation still solves only
its first operand.

#### Shape

- `Sym { state, value, incidences, loc }`, `Incidence { equation, next }`,
  `Equation { operands: IdList<SymTag>, data, loc }`, plus `EquationArena` and
  `IncidenceArena`.
- `ResourceInstance::operands: IdArena<SymTag>` holds every operand list.
- `Computation` is renamed `EquationData`; the `SymId` members inside its
  alternatives move into the operand list. `CHoleSize` is deleted: a hole's
  size symbol simply has no equation.
- `GraphEvaluator::tryEvaluate(EquationId, SymId) -> std::optional<Value>`
  keeps the current forward-only behaviour: `operands[0]` is the output,
  unknown inputs and non-invertibility return `nullopt`, contradictions throw.
  `force(sym)` walks `Sym::incidences`; a sym with no incidence is unknown.
- Instantiators create syms and nodes only. A post-pass creates the structural
  equations from the finished tree, and lowering creates the expression
  equations. The post-pass is what lets `CStart`/`CEnd`/`CSum` name the
  preceding or following siblings.
- `Journal::addEquation(...)` allocates the operand run, the equation, and one
  incidence per operand; `Allocation::Kind` gains `Operands`, `Equations`, and
  `Incidences`. Equations and incidences are immutable, so no change entry is
  needed for them; prepending an incidence journals the sym's old head.

#### In scope

- Every current equation kind, forward-only.
- Rez's `LayoutBuilder` and DeRez's `LayoutInstantiator` both use the post-pass.

#### Out of scope

- Solving for any operand other than `operands[0]`; inversion; interval
  domains; a solver.
- Multiple equations for the same sym (the structure allows it; nothing
  creates it yet).
- Forcing `CEnd`/`rootEnd`.
- Equation-level verification, propagation, or pruning stages.

#### Validation

- All 11 host tests pass, including `GraphSuite` and `SymbolicRegressions`.
- Compiled and decoded output is byte-identical to the previous commit.

#### As built

`Sym` no longer holds a computation; equations live in their own arena and are
linked through per-sym incidence lists. `Journal::addEquation` allocates the
operand run, the equation, and one incidence per operand, so rollback truncates
all three.

Two deliberate details:

- `force` catches an equation's `UnknownValue`, keeps the message, and tries
the next incidence. When nothing succeeds it rethrows the last message, so a
lone failing equation (a DeRez string with no value, for example) still
reports its own reason instead of a generic one. `tryEvaluate` keeps the
documented `optional` contract and maps unknown to `nullopt`.
- `CStringSize` is created even when no value symbol exists, with `[out]` as
its only operand. The equation reports that the string content is unavailable;
without it the node's size would silently have no equation and the diagnostic
would be lost.

`buildStructuralEquations` (`Rez/Core/GraphBuild.cc`) creates `CStart`, `CEnd`,
and `CSum` from the finished tree; leaf size equations stay with their
instantiators. Step 7 also deleted `CHoleSize`: a hole's size symbol is simply
allocated bare.

Step 10 replaced the recursive `force` described here with worklist
propagation; the equation model itself is unchanged.

### Step 8: shared boundaries, arithmetic positions (done)

#### Goal

Delete `CStart`, `CEnd`, `CStartFromEnd`, `CPosition`, and `CSum`. Positions
become one chain of shared boundary symbols, and every field contributes
exactly one structural equation: `end = start + size`.

#### Shape

- `buildStructuralEquations` assigns `end` top-down:
  `end(c_i) = start(c_{i+1})` (the same symbol), the last child's end is the
  parent's end, and the root's end is `rootEnd` in DeRez or a fresh terminal
  symbol in Rez. `start` symbols stay where instantiation allocated them.
- `makeSequence` gives a sequence its first child's `start`, so `addNode` only
  allocates a start for a node that has none (leaves and empty sequences).
- Per field: `end = start + size` (`CBinary` Add). Per non-empty sequence:
  `size = end - start` (`CBinary` Sub). An empty sequence has no extent, so a
  copy (`CBinary` Add with zero) links its two boundaries and its size is the
  constant zero.
- `RootStart` is a `CConstant 0` equation on the root's start symbol. A label
  reference lowers to a copy of the label node's `start`; `CPosition` is gone.
- `CPeek` stays: it is the only I/O equation and is not structural.

#### Consequences

- Right-anchored derivation is gone. Recovering it means solving the same Add
  equation for a non-first operand, which the current evaluator cannot do.
  Nothing forced an end before this step, so no behaviour is lost, but back
  moves now depend on operand solving.
- `size(root)` is `RootEnd - RootStart` in DeRez, so the "layout covers the
  resource" size comparison no longer rejects anything. Contradiction
  detection in the equation system will replace it; until then the round-trip
  comparison is the authoritative check.

#### Validation

- All 11 host tests pass.
- `GraphSuite` checks boundary identity (`end(a) == start(b)`) and the forward
  chain instead of right-anchored derivations.

#### As built

`Rez/Core/GraphBuild.cc` now assigns ends and emits the per-node relations;
`LayoutInstantiator::addNode` no longer allocates an `end` symbol. The five
kinds are gone from `EquationData`, `GraphEvaluator::evaluate`, and the
documentation. `GraphSuite` replaced the right-anchor tests with
`boundariesAreSharedBetweenSiblings` and `rootEndAnchorsTheLastBoundary`. All
11 host tests pass.

### Step 9: one layout builder with data hooks (done)

#### Goal

Converge `LayoutBuilder` (Rez) and `LayoutInstantiator` (DeRez). They differ
only in where field values and container structure come from, not in how a
layout is built.

#### Shape

`LayoutBuilder` (`Rez/Core/LayoutBuilder.{h,cc}`) owns all shared machinery:
node and symbol creation, `makeSequence`, scope creation, the field-list loop,
simple/compound/fill/label instantiation, the structural pass, and lowering.
Its data hooks have schema-only defaults:

| Hook | Default | Rez override |
|---|---|---|
| `rootLocation` | first field's location | first data token's location |
| `takeValue` | `field.value` | consume an item when the schema has no value |
| `takeCompound` | empty | consume the item, accept a compound item or compound expression, resolve named values |
| `instantiateArray` | hole | instantiate elements, register counts and constraints |
| `instantiateSwitch` | hole | select the case by tag and instantiate it |
| `checkListEnd` | no-op | reject unconsumed items |

`DataCompoundLayoutBuilder` (`Rez/Core/DataCompoundLayoutBuilder.{h,cc}`) is
the Rez subclass. It owns the token cursor, `countSlots`, named-value
resolution, and the array path bookkeeping. `LayoutInstantiator` is deleted;
the DeRez driver uses `LayoutBuilder` directly with `resourceBits`.

`build(type)` also sets `rootSize` and (when `resourceBits` is given) `rootEnd`,
so the drivers no longer duplicate that. `LayoutBuilder`'s unused
`Context&` parameter is gone.

#### Behaviour changes

- `char` and constant-width strings now share one rule in the base: a constant
declared width produces a constant bit size (with the `pstring`/`wstring`
caps and prefix), otherwise `CStringSize`. This drops DeRez's
`SimpleType::String`-only branch and Rez's `CStringSize` use for constant
widths; both compute the same size.
- Because `pstring`/`wstring`/`cstring` can now have a known size in DeRez,
`LayoutDecoder::decodeSimple` rejects those types explicitly instead of relying
on "size unknown".

#### Out of scope

- Sharing the cursor itself with the base: the cursor is Rez-only, and nested
  bodies (array elements, switch cases) save and restore it inside the
  subclass.
- Any change to the structural pass or the equation model.

#### Validation

- All 11 host tests pass.
- Decoded and compiled output is byte-identical.

#### As built

`Rez/Core/LayoutBuilder.{h,cc}` holds the base and
`Rez/Core/DataCompoundLayoutBuilder.{h,cc}` the Rez subclass. `Compile.cc`
keeps `Materializer`, `RezBitSource`, and `compileResource`; `Decompile.cc`
keeps only `LayoutDecoder` and `decodeResource`. All 11 host tests pass.

### Step 10: propagation-based evaluation (done)

#### Goal

Replace on-demand recursive forcing with worklist propagation. `force` becomes
a query over a settled graph. This removes the evaluator's dependency stack and
the `Evaluating` state, and it makes evaluation order-independent.

#### Shape

The journal collects work; the driver applies it.

- `Journal::addEquation` appends every still-unknown operand to a pending list;
  `Journal::setSym` appends the sym. `takePending()` hands the list to the
  evaluator and clears it. Checkpoints record the pending-list depth, so a
  rollback drops work for syms whose equations were undone.
- `GraphEvaluator::apply(pending)` drains the list and propagates to a fixpoint:
  a pending sym that is still `Unknown` enters the worklist; one that is already
  `Known` or `Failed` (changed outside the evaluator) enqueues the operands of
  all its incident equations.
- For a popped sym, the incidence equations that solve for it are evaluated. A
  value marks the sym `Known`; a non-value leaves it `Unknown` and moves to the
  next incidence; `EvalError` marks it `Failed`. Both transitions enqueue the
  operands of all incident equations.
- Equations read operands through `read()`, which returns `nullopt` while a sym
  is undecided and throws only for a failed one; `evaluate()` is therefore
  `optional<Value>`.
- A `CPeek` also reads layout state that is not in its operand list. The bit
  source reports the first undetermined sym it hits by throwing `UnknownValue`,
  which now carries the queried `SymId`; the peek records it with
  `Journal::addDependency` (an incidence that is not an operand) and returns
  `nullopt`. One sym is enough: when it becomes known the peek is retried, and
  the next attempt records the next blocking sym.
- `force` is a plain read. An unknown sym throws `UnknownValue`, which is the
  signal of the query surface; `Materializer` and `LayoutDecoder` treat it as a
  failure.
- There is no `Evaluating` state, no dependency stack, and no `CycleError`.

Propagation is not visible to drivers: they call `apply(takePending())` and then
query. `compileResource` does this before checking array constraints;
`decodeResource` does it before constructing the decoder.

#### Behaviour changes

- A self-referential declared string width (the ppat idiom) no longer resolves
  during propagation in any driver; Step 11 adds the Rez fallback.
- Forward peeks (`Issue250`) work: the blocking sym becomes an incidence, so the
  peek is retried when it becomes known.

#### Out of scope

- Cycle detection and a cycle-aware fallback for self-referential widths
  (Step 11 handles the Rez case without cycle analysis).
- Re-recording dependencies after a DeRez move retires layout state without
  resolving it; a move that resolves the recorded sym is covered by the edge.
- A separate propagation stage in the driver. (Settled since: there is none,
  the graph propagates; see Decisions item 17.)

#### Validation

- All host tests pass, including `Issue250`.
- Rez/DeRez output is unchanged everywhere else.

#### As built

- `Journal` gained `pendingSyms`, `takePending()`, the pending depth in
  `Checkpoint`, and `addDependency` for incidences that are not operands.
- `GraphEvaluator` gained `apply`, `enqueue`, `enqueueNeighbors`, `evaluateSym`,
  and an `optional`-returning `read`/`evaluate`; `CycleError`,
  `SymState::Evaluating`, the forcing stack, and the re-evaluating
  `explainUnknown` are gone. `UnknownValue` moved from `Expr.h` to `GraphEval.h`
  and carries the queried `SymId`.
- `evaluate` takes the `EquationId` so a peek can record its dependency.
- `force` asserts the pending list is empty, so every caller must apply first.
- 12/12 tests pass.

Step 13 replaces the symbol worklist with an equation worklist and the
`evaluate`/`read` pair with the `tryEvaluate` overloads.

### Step 11: three string-size cases and the Rez width fallback (done)

#### Goal

Stop modelling a string's size as one equation over content and declared width.
The declared size does not depend on the content, and the content-based size
has no meaning in DeRez. Splitting them removes a false dependency and gives
DeRez a sizing route, and it lets Rez fall back to the content when a declared
width can never resolve.

#### Shape

At instantiation a string field gets exactly one of:

| case | when | equation |
|---|---|---|
| declared | width expression, not constant | `CDeclaredStringSize [out, declared]` |
| content | Rez, no width expression | `CStringSize [out, value]` |
| none | DeRez, no width expression | no equation; bare size sym |

A constant width expression still becomes a constant size, computed by
`declaredStringBits`, which is shared with the declared equation. The type is
carried in the equation payload (`SimpleType`), not as a `NodeId`.

In `compileResource`, after the graph settles, `Materializer` repeatedly does:

1. scan the node arena for string fields whose `declared` sym is still
   `Unknown`;
2. give each one's size the content equation and clear `declared` on the node;
3. `settle` again.

#### Why after settling is enough

Rez adds no equations after instantiation and has no holes, so an unknown left
at quiescence can only be caused by a dependency cycle; it will never resolve
on its own. No cycle analysis is needed.

#### In scope

- The three-way split; `declaredStringBits` shared by instantiation and the
  declared equation.
- The Rez fallback pass, iterated because one fallback can unblock another
  field's width.
- Clearing `declared` on the node, so emission does not normalize against a
  width the fallback overrode.

#### Out of scope

- Comparing a width that resolves after the fallback with the chosen size, i.e.
  contradiction detection.
- Any fallback in DeRez, where there is no content symbol and quiescence is not
  final.

#### Validation

- `SymbolicRegressions` regains the `PPAT` case (`01020304050607080000`);
  `SelfReferentialWidth.r` and the `KnownFailure` helper are gone.
- `GraphSuite` checks that `CDeclaredStringSize` stalls without content.
- All host tests pass.

#### As built

- `EquationData`: `CStringSize{SimpleType}` is content-derived;
  `CDeclaredStringSize{SimpleType}` is declared-width-derived.
- `GraphEvaluator::normalizeString` takes a `SimpleType` instead of the whole
  `StringFieldData`.
- `Materializer::fallBackUnresolvedStringWidths` performs the pass;
  `compileResource` loops `settle` / fallback before checking array constraints.
- 11/11 tests pass (the ppat known-failure test is replaced by the real case).

### Step 12: structural equations in the builder (done)

#### Goal

Remove `buildStructuralEquations` as a separate post-pass. Boundary assignment
is part of instantiation, so every instantiate function knows the node's two
boundaries and the tree is never briefly inconsistent.

#### Shape

Every instantiate function takes `(SymId start, SymId end)` and returns a node
whose `start`/`end` are exactly those. The relations are emitted while the node
is created:

- a field: `end = start + size`;
- a sequence: `size = end - start`;
- an empty sequence: additionally `end = start + 0`, since nothing else defines
  its end.

`instantiateFields` allocates one shared boundary symbol per gap before
creating the children: `start, b1, ..., b{n-1}, end`. Child `i` gets
`(b{i}, b{i+1})`, so sibling boundaries are one symbol by construction and
need no linking equation.

The root is set up in `build`: start is the constant zero, end is `RootEnd` in
DeRez and a bare symbol in Rez (defined by the last field).

Arrays are the one dynamic case: the element count is discovered while
consuming the stream, so each element gets a fresh trailing boundary and the
last one is linked to the array's end with `end = last + 0`. The switch case
body is a static field list, so it receives the switch's boundaries directly.

#### In scope

- Passing boundaries through every instantiate function, including the
  `instantiateArray`/`instantiateSwitch` hooks and the data-driven overrides.
- Moving the root anchors into `build`.
- Deleting `buildStructuralEquations`, `placeNode`, and the `addNode` helper
  that allocated a start when none was given.

#### Out of scope

- Removing the array's trailing zero-distance link; it exists because the
  element count is not known in advance.
- Adding equations for the end boundary of a field that already has one.

#### Validation

- All host tests pass unchanged.
- `GraphSuite`'s boundary tests now drive the real builder instead of a
  hand-built tree.
- Sample resources (`Dialog`, `SharedLibrary`, `LauncherIcon`) still compile.

#### As built

- `LayoutBuilder`: `instantiateFields`, `instantiateField`,
  `instantiateSimpleField`, `instantiateCompoundField`, `instantiateFillField`,
  `instantiateHole`, `instantiateArray`, and `instantiateSwitch` all take
  `start`/`end`; `addFieldNode` and `makeSequence` emit the relations.
- `DataCompoundLayoutBuilder` threads the boundaries through array elements
  and switch cases.
- `GraphBuild.{h,cc}` keeps only the `addEquationSym`/`addEquationTo`/
  `addConstantSym` helpers.
- 11/11 tests pass.

### Step 13: equations are the work item (done)

#### Goal

Make the evaluator's queue mean "equations to re-check" instead of "syms that
might be evaluable", and give each equation kind one implementation whose
contract is "here are my operand values, here is what I can derive".

#### Shape

- `Journal` collects **equations**: `addEquation` queues the new equation
  (whether or not its operands are known), and `setSym` queues every equation
  that mentions the sym. `takePendingEquations()` returns them; checkpoints
  record the list depth.
- `GraphEvaluator::apply()` drains a worklist of `EquationId`s.
  `evaluateEquation(id)` builds `in[i]` (`const Value*`, `nullptr` = undecided)
  and a parallel `out[i]` (`optional<Value>`), calls the dispatcher, then writes
  each derived value into a sym that is still unknown and queues that sym's
  incident equations.
- `tryEvaluate` is both the dispatcher (over `EquationData`, via `std::visit`)
  and the per-kind overload set. Each overload fills the result slots it can and
  throws `EvalError` on a contradiction.
- `solvesFor`, `enqueue`, `enqueueOperands`, `enqueueNeighbors`, `read`, and
  `SymState::Failed` are gone. A sym is `Unknown` or `Known`; an invalid state
  is an equation error that escapes `apply` into the driver.
- The forward-only bodies write `out[0]` only when `in[0]` is undecided, so
  re-checking a complete equation is a no-op until verification is implemented.

#### Why the trigger is right

A transition is not work by itself. Queueing the equations that mention the
sym is exactly what the evaluator would do after computing a value, so manual
sets and computed values share one rule. Because the transition that makes the
last operand known queues the equation, "all operands known" is reached
without a separate verification pass — that is where the mismatch check will
live.

#### Out of scope

- Writing the reversibility or mismatch-checking bodies; duplicate operands are
  ignored until then (the equation re-checks itself after producing a value).
- Deduplicating the worklist.

#### Validation

- All host tests pass.
- `declaredWidthValidatesAndMemoizes` now expects `apply` to throw, since the
  error belongs to the equation.
- `rejectsTrailingBytes` expects the round-trip rejection: `size(root)` is
  `RootEnd` by construction, so the old size comparison is vacuous.
- `Dialog`, `SharedLibrary`, and `LauncherIcon` still compile.

#### As built

- `Journal`: `pendingEquations`, `takePendingEquations()`, `setSym` expanding
  the sym's incidences.
- `GraphEvaluator`: `apply`, `evaluateEquation`, `enqueueIncidentEquations`, the
  `std::visit` dispatcher, nine per-kind `tryEvaluate` overloads, and
  `std::vector<EquationId> worklist`.
- 11/11 tests pass.

### Step 14: schema-value check equations in DeRez (done)

#### Goal

Make the graph able to compare a field's schema value with the resource bits, so
a mismatch can be detected during propagation instead of only by the final
round-trip gate.

#### Shape

The base `LayoutBuilder::instantiateSimpleField` runs for DeRez when
`resourceBits` is set. For a fixed-width scalar field whose schema supplies a
value (`f.value.valid()`), the value symbol gets a second equation:

```
CPeek [value, start(field), 0, width(field)]
```

The first definition is the lowered schema expression; the second read comes
from the resource. No new symbol is needed: `value` is the `X` of the design,
with `X == field expression` already present and `X == peek(field address)`
added.

The equation is queued like any other and is inert while the value is already
known, which is the common case for constants. It becomes observable once the
conflict check is in place.

#### In scope

- Emission for `boolean`, `byte`, `integer`, `longint` (the types with a static
  width), scoped by `resourceBits` so Rez is unaffected.
- A `GraphSuite` test that builds a schema-valued field in DeRez mode and checks
  that the value symbol has two incidences and still resolves to the schema
  value.

#### Out of scope

- Verification when all operands are known (the next step).
- Strings, `char`, compounds, and bitstrings with symbolic width: they need a
  field-read form that carries the field's value semantics, not a raw bit peek.

#### Validation

- All host tests pass.

#### As built

- `LayoutBuilder::instantiateSimpleField` adds the `CPeek` equation after
  creating the field node.
- `GraphSuite/schemaValuedFieldIsAlsoReadFromTheResource` covers it.
- 11/11 tests pass.
- Divergence: attaching the read to the value sym compares raw, sign-extended
  bits with the schema expression. That cannot express Rez's folding rules, so
  Step 15 replaces it with a stored sym and a `CFieldValue` equation.

### Step 15: bit-faithful field-value equations (done)

#### Goal

Make the schema-value check honour Rez's numeric rules instead of comparing raw
bits, so `-1` and `255` are both accepted for `0xFF` in a byte field, `unsigned`
is respected when unfolding, and out-of-range schema values are rejected as
Rez rejects them.

#### Shape

For a numeric field with a schema value in DeRez, instantiation allocates a
**stored** symbol and attaches two equations to it:

```
stored == CPeek(start, 0, width)
stored == CFieldValue{isUnsigned}[value, width]
```

The field's `IntFieldData::value` stays the schema expression. `stored` is the
canonical pattern a peek returns (sign-extended from `width`); `CFieldValue`
relates it to the schema value:

```
fold(value, width)    = signExtend(value & mask(width), width)
unfold(stored, width) = isUnsigned ? (stored & mask(width))
                                    : signExtend(stored & mask(width), width)
```

Folding rejects a value outside `-(2^(width-1)) .. 2^width-1`. Both directions
are allowed: the equation derives whichever side is unknown and verifies when
both are known. Width is an operand, so `bitstring[expr]` participates.

`CPeek` now performs the sign extension for both drivers; the bit sources return
raw bits. A peek whose value is already known verifies instead of silently
ignoring the equation.

#### In scope

- `CFieldValue` equation kind and `tryEvaluate` overload.
- Separate `stored` sym per schema-valued numeric field, covering `boolean`,
  `byte`, `integer`, `longint`, and `bitstring`.
- Fold/unfold, range rejection, and mismatch detection during propagation.
- Tests for: agreement, mismatch, both spellings of a byte pattern, unfold with
  and without `unsigned`, and range rejection.

#### Out of scope

- Reversing `CBinary`, so unfold cannot yet reach a layout-derived schema
  expression (`labelB - labelA`).
- Field-read semantics for strings, `char`, `point`/`rect`, and named-value
  output.
- General verification for the structural equation kinds.

#### As built

- `LayoutBuilder::instantiateSimpleField` emits both equations, scoped by
  `resourceBits` so Rez is unaffected.
- `GraphSuite/schemaValuedFieldIsAlsoReadFromTheResource` checks that the value
  sym keeps the schema value and that the stored sym agrees with the bits.
- `GraphSuite/schemaValuedFieldRejectsAResourceMismatch` and
  `GraphSuite/fieldValueUnfoldsTheStoredPattern` cover the new directions.
- `DecompileSuite/rejectsSchemaValueMismatch` now expects the early "does not
  match" error rather than the round-trip gate;
  `byteFieldAcceptsBothSpellingsOfAPattern` and
  `rejectsSchemaValueOutsideTheFieldWidth` cover the byte rules.
- 12/12 ctest entries pass; `Dialog`, `SharedLibrary`, and `LauncherIcon` still
  compile with `Rez`.

## Test strategy

### Compile regression tests

Create unit tests that compile small schemas/resources and compare exact bytes
(hex). Priority cases:

1. `FONT` from issue #250 (must finish in milliseconds and produce the same
   288-byte bitmap, 43+43 tables, empty optional arrays).
2. `FOND` with conditional arrays and label-indexed tables.
3. `ppat` with the self-referential `hex string [(ColorTable - PixelData)/8]`.
4. `cfrg` (computed offsets from forward array labels).
5. `icns` in Rez mode (`#if derez` else branch).
6. `DITL` nested switches.
7. `MENU` open-ended array (Rez side) and all-constant array separator cases.
8. Nested arrays with `$$CountOf` / `$$ArrayIndex` and label subscripts.
9. `hex string` with too-short/too-long content (truncate/pad).
10. `pstring`/`wstring` length clamping and padding.
11. Zero-width fields, very large/negative computed lengths (must error, not
    hang).
12. The EVIL example and its `EVI2` variant (forward `$$CountOf` in a string
    length, plus a forward label used before the array). Expected bytes are
    recorded in the language notes; the historical Rez passed EVIL but
    silently miscompiled EVI2.
13. Issue #250 `FONT`, byte-comparing against the Apple-generated golden
    resource.

Golden fixtures: `Samples/**/*.r` and `LaunchAPPL/Server/*.r` are the
end-to-end corpus. The Apple emulator can generate authoritative fixtures for
any input that uses Apple-compatible syntax; store those under a test
fixtures directory. Existing `build/build-target*/**/*.r.rsrc.bin` files were
generated by a previous build and may differ; prefer freshly generated
fixtures from Apple Rez or from the new implementation once it is trusted.

### DeRez tests

- **Round-trip**: for each fixture resource, `DeRez -> Rez -> compare` must be
  byte-identical.
- **Fallback**: resources whose schema is not reversible must produce a
  `data` statement whose recompilation is byte-identical.
- Corpus: all resources in the built `.APPL`/`.rsrc` outputs, plus the
  standard types in the universal interfaces.
- Specific hard cases, for future typed-DeRez coverage: FONT, FOND, MENU,
  DITL, cfrg, icns, PICT (`$$PackedSize`), INTL (long forward-label chains),
  `flac` (expected fallback), and the EVIL example as the target for equation
  solving.
- **Data-only skeleton**: implemented. `Rez/Test/DeRezRoundTrip.cmake`
  (CTest `DeRezRoundTrip`) compiles a fixture, DeRezzes it, recompiles the
  output, DeRezzes again, and compares the texts. The fixture covers numeric
  and high-bit type codes, escaped names, numeric attributes, empty data, and
  negative IDs. Manual checks also round-tripped the built
  `dialog.r.rsrc.bin`, `WDEF`, `wdefshell.r`, `LauncherIcon.r`, and
  `HelloWorld.APPL` resources.

### Tooling

- Add a `--dump-ir` / `--trace-expr` debug mode (optional) to inspect symbol
  dependencies.
- Keep `-v` diagnostic output useful but never make it part of correctness;
  `--debug-comments` (`-d`) embeds the same explanation in the output.
- Add timeouts/bounded memory to the test harness so hangs fail loudly.
- Use the Apple emulator as a differential oracle where useful; parity is not
  a requirement.

## Plan revisions and divergence log

### 2026-10-19: original combined notes split

The original `2026-10-18-rez-language-and-architecture-notes.md` mixed
language research, target architecture, and implementation status. It was
split into:

- `2026-10-18-rez-language-notes.md` — language and research findings;
- `2026-10-19-rez-derez-architecture.md` — target architecture;
- this implementation plan — as-built history and future steps.

### 2026-10-19: Milestone 1 as-built divergences

Recorded above under Milestone 1:

- parser switched to emit the core AST directly;
- conversion adapter removed;
- arena/child-range shapes corrected;
- legacy engine deleted in the same milestone.

These are preserved as history, not retroactively edited into the original
sub-step list.

### 2026-10-19: current plan Step 1 as built

Step 1 was implemented as described above. The implementation matched the
intended purpose, but one written validation criterion was too broad:
universal RIncludes parse 68/81, not all 81. The remaining failures are the
previously known parser-feature gaps, not regressions from this step.

A Step 1b follow-up (parser coverage for the remaining RIncludes) was added to
course-correct. It is not retroactively folded into Step 1, and it does not
change the already-implemented type-file environment.

### 2026-10-19: Step 2b implemented

Step 2b added the decoder infrastructure and the round-trip oracle. The
initial decoder intentionally supports only fixed-width scalars, constant
fields, labels, fill, and align; strings, compounds, arrays, and switches are
rejected.

DeRez still emits data-only output. The next step can use `decodeResource`
without changing the fallback contract.

### 2026-10-19: Step 2a-i implemented

Step 2a-i added the shared `Rez/Format` module and moved DeRez's data-only
printing onto it. The document algebra uses one-level indentation and supports
both tab and space styles; alignment reaches exact columns with full
indentation units plus remainder spaces.

DeRez output is now produced through `formatDataResource`. The printer
remains independent of the postponed lossless Rizz layer.

### 2026-10-19: Step 1b implemented

Step 1b raised RIncludes parse coverage to 80/80 type-declaration headers.
`SIOW.r` is exempt because it defines concrete resources for an unsupported
Apple library and is not a type header.

The implementation added `cstring`, keyword identifiers and case tags,
`$$PackedSize` parsing, and the relational/modulo operators. `$$PackedSize`
evaluation in Rez remains explicitly unsupported; DeRez-side PackBits support
is future work.

### 2026-10-19: DeRez CLI scope narrowed

Step 1 was initially implemented with `--data-only`, `--only`, `--skip`, and
single-dash aliases for the Apple-style spellings. That was broader than the
intended CLI scope: Apple command-line compatibility is a deliberate non-goal.

The options were removed. Data-only output is now simply what happens when no
type files are passed. The history above is left in place; the current Step 1
as-built description reflects the narrowed CLI.

### 2026-10-19: Node representation settled

The working layout uses one `Node` type with inlined common layout fields and
one kind-specific payload variant. Holes are payload alternatives, not a
second arena and not a separate tree implementation. `simpleType` and the
field-specific data live only in the payloads that need them; `kind` is
derived from the payload.

This keeps the solved Rez layout and the partial DeRez layout the same shape:
the partial version has hole payloads, and completeness is an invariant that
rejects remaining holes.

### 2026-10-19: Step 2c implemented

The existing Rez layout tree was migrated to the kind-specific payload `Node`
shape ahead of holes. Common layout fields are inline in `Node`; `NodeKind` is
derived from the payload; field-specific data lives only in the field
payloads. No Hole payloads were added in this step.

### 2026-10-20: Step 3 implemented with a direct decoder

Step 3 was implemented as a direct left-to-right decoder that produces the
data tree and verifies it with the round-trip oracle. It does not build a
partial LayoutTree and does not use Hole payloads. For the fixed-size subset
there is nothing to search or backtrack, so the hole machinery has no role
yet; it remains part of the future general design for variable-size and
ambiguous decoding.

### 2026-10-22: Step 5 implemented with three deviations

Step 5 landed as planned except for the following, each recorded in its
sub-step:

- Subscript arguments are evaluated with `evalConstExpr` instead of a
dedicated `IntLit`/`ArrayIndex` helper. This accepts more constant forms and
still rejects layout-dependent ones.
- Step 5e also removed `Evaluator`'s `EvalServices` inheritance, because that
inheritance existed only to serve `CEvalExpr`. Step 5f consequently covered
the DeRez `Decoder` only.
- Steps 5h, 5i, and 5j are one commit: the library and the test target
cannot compile while only part of the removal is in place.

The temporary Step 3 decoder lost the ability to resolve an
already-decoded label inside a width or fill count, because `evalConstExpr`
rejects labels. The general decoder resolves those through the symbol graph.
No current test or fixed-size schema depends on it.

### 2026-10-22: classes and modules renamed for role clarity

After Step 5 the names no longer matched the code:

- `Compiler` → **`LayoutBuilder`**: it instantiates and lowers, while the
  Compiler is the whole module (`compileResource` plus its helpers).
- `Evaluator` → **`Materializer`**: it no longer evaluates, and the name
  collided with `GraphEvaluator`. Its job is the architecture document's
  Materialization sequence.
- `Core/Eval.{h,cc}` → **`Core/Expr.{h,cc}`**: the module handles expression
  operators, constant evaluation, folding, and lowering.
- `Core/Force.{h,cc}` → **`Core/GraphEval.{h,cc}`**: the module evaluates the
  symbol graph.

Includes, the CMake source list, `Rez/README.md`, and the architecture
file map were updated. The `RezEvalTests` target and `EvalTests.cc` became
`RezExprTests` and `ExprTests.cc` for the same reason. Earlier as-built
text keeps the old names, because history is not rewritten. All 11 host
tests pass after the rename.

### 2026-10-24: layout tree has one grouping kind

`Compound`, `Array`, and `Switch` were removed from `NodeKind` and from the
`NodePayload` variant. `point`/`rect` values, array elements, and the selected
switch case now all instantiate as `Sequence` nodes. Arrays and switches stay
schema constructs (`ArrayField`, `SwitchField`) and are resolved during
instantiation, so a solved Rez layout has no node kind for them. The Step 2c
as-built text still lists the removed payloads, because history is not
rewritten. A future DeRez switch will be a hole payload rather than a node
kind. All 11 host tests pass.

### 2026-10-24: two hole kinds, right anchor, retryable unknown

Replaced `FieldsHoleData`/`ElementsHoleData` with `ArrayElementsHoleData` and
`SwitchHoleData`, each holding only a `FieldId`. Instantiation no longer
requires a known address, so only repetition and branch choice are structural
unknowns; a declared-count array is instantiated without a hole. Holes carry no
cursors, boundaries, or count range; their size is `CHoleSize` and stays
unknown until the hole is removed.

Added `CEnd` (right-anchored end), `CStartFromEnd` (`end - size`, chosen by a
back move rather than used as an automatic fallback), `CPosition` (a zero-size
marker known from either side; label lowering now emits it), and
`ResourceInstance::rootEnd`, which only DeRez sets. Variable-size back decoding
is out of scope.

`GraphEvaluator::force` now returns a symbol to `Unknown` for `UnknownValue`
instead of marking it `Failed`, so an unresolved hole can become known later in
the same decode. Other exceptions still mark it `Failed`.

New `GraphSuite` in `RezUnitTests` covers unknown propagation and retry,
right-anchored end/start derivation with the `end - start == size` invariant,
and the `CPosition` fallback. No decoder passes were added; `Decompile.cc`
still uses the direct Step 3 path. All 11 host tests pass.

### 2026-10-24: string fallback is a symbol, caches removed

`GraphEvaluator::stringCache` was a pure memo and is gone.
`GraphEvaluator::stringFallback` was effectively write-only while that cache
existed: the cache made the first result final, so the flag was set and never
read. The decision now lives in a `CDeclaredWidth` symbol on each string field
(`-1` when the self-referential width falls back to the content length), so it
is memoized once per occurrence and is covered by symbol rollback instead of
being evaluator-owned `NodeId`-keyed state. `StringFieldData::width` is replaced
by `declared`; a char width is used directly because it cannot cycle. New
`GraphSuite` cases cover the normal width, the negative-width error, and the
sticky fallback. All 11 host tests pass, including `SymbolicRegressions`.

### 2026-10-24: undo journal implemented

Every `ResourceInstance` mutation now goes through `Journal`
(`Rez/Core/Journal.h`). Its entries are a `std::variant` of allocations (a container
size to restore), symbol changes, node changes, and label/count changes. The
journal owns the checkpoint stack: `checkpoint()` records the journal top and
`rollback()` replays entries in reverse. `Arena::truncate` reclaims branch
allocations; there is no separate snapshot.

The journal is non-optional for now: Rez journals its construction-time
mutations too and never rolls back. `LayoutBuilder`, `GraphEvaluator`, and
`lowerExpressions` take a `Journal&`. `GraphEvaluator` records one symbol
change per force attempt; lowering records the replaced computation on its
placeholder symbols.

`ResourceInstance` gained a `LabelKey` alias, and the journal entries use it.
New `JournalSuite` tests cover allocation truncation, object and table
restoration (including label overwrites), and nested checkpoints. All 11 host
tests pass.

### 2026-10-24: Step 6 implemented

The direct Step 3 decoder was replaced by the layout-first driver in
`Rez/Core/Decompile.cc`: `LayoutInstantiator` builds the schema-only layout
(arrays/switches become holes, `rootEnd` is set, `CEnd` is created) and
`LayoutDecoder` walks schema and layout in parallel, reading at derived starts
and forcing on demand. `DeRezContext` was removed from `Decompile.h`.
`GraphEvaluator::prepareString` now raises `UnknownValue` when a DeRez string
has no value symbol.

Divergences: arrays are always holed in this phase, even with a declared
count, because there are no moves; constant-field verification remains deferred
to the round-trip check; `CEnd` is not forced. All 11 host tests pass.

### 2026-10-24: id lists are arenas; syms stop owning computations

Two shape decisions were settled before implementing Steps 6b and 7.

First, lists of IDs get a tag and an arena of their own:
`IdArenaTag<Tag>`, `IdArena<Tag> = Arena<IdArenaTag<Tag>, Id<Tag>>`, and
`IdList<Tag> = Range<Id<IdArenaTag<Tag>>>`. `Range` keeps its meaning — a
contiguous range of IDs in one arena — and is now used only for id lists.
Earlier proposals named the element handle `Ref` and the storage `Pool`; both
were rejected because `Arena` already provides the storage and neither name
says "a list of IDs". `FieldRange` and the raw `childFirst`/`childCount` pair
are both replaced by `IdList`.

Second, `Sym` becomes a value cell and equations become separate objects: a
sym holds its state, its value, and the head of its incidence list; an
equation holds an operand list, a kind payload, and a location. `operands[0]`
is the conventional output, but nothing enforces direction. `CHoleSize`
disappears because a hole's size sym simply has no equation. Rollback needs no
new mechanism: operand runs, equations, and incidences are allocated and
truncated, and prepending an incidence is a symbol change.

### 2026-10-24: Step 7 implemented

`Sym` is a value cell and equations are separate immutable objects, linked
through per-sym incidence lists. `force` tries each incidence and keeps the
last unknown message; `tryEvaluate` keeps the documented `optional` contract.
Leaf size equations are created by the instantiators; `CStart`, `CEnd`, and
`CSum` come from `buildStructuralEquations` after the tree is complete, because
their operand lists need the final child lists. `CHoleSize` is gone: a hole's
size symbol is allocated bare. All 11 host tests pass.

### 2026-10-24: Step 8 implemented

The five position-specific equation kinds (`CStart`, `CEnd`, `CStartFromEnd`,
`CPosition`, `CSum`) were deleted. A field now contributes one relation,
`end = start + size`, and a sequence contributes `size = end - start`. Sibling
boundaries are one symbol: `end(c_i)` *is* `start(c_{i+1})`, assigned top-down
by `buildStructuralEquations`, so no boundary equation exists at all.

Two consequences are recorded in the step: right-anchored derivation now needs
operand solving, and DeRez's layout-covers-resource size comparison is vacuous
until contradiction detection exists. The round-trip check remains the
authority. Empty sequences need a copy equation because their two boundaries
are distinct symbols with zero distance. All 11 host tests pass.

### 2026-10-24: Step 9 implemented

`LayoutBuilder` is now one class with six data hooks whose defaults are the
schema-only behaviour; `DataCompoundLayoutBuilder` overrides them for Rez. The
Rez-only cursor, array bookkeeping, and named-value resolution moved to the
subclass, and `LayoutInstantiator` is gone.

`build(type)` sets `rootSize` and optional `rootEnd` for both drivers. Constant
string widths now produce constant sizes in both drivers, so DeRez's
`SimpleType::String`-only branch disappeared; `decodeSimple` rejects
`pstring`/`wstring`/`cstring` explicitly, since their sizes can now be known
before the decoder checks them. All 11 host tests pass.

### 2026-10-25: Step 10 implemented, two regressions pinned

`GraphEvaluator` now propagates instead of forcing. `Journal` collects pending
syms (`addEquation` adds unknown operands, `setSym` adds the sym) and the
driver calls `apply(takePending())`; `force` is a read that asserts the pending
list is empty. The `Evaluating` state, the dependency stack, `CycleError`, and
the `CDeclaredWidth` content-length fallback are gone.

Two fixes came out of building it. Propagation must enqueue the operands of
*all* incident equations when a sym becomes known, not only those of the
equation that produced it; otherwise a consumer that was skipped while an
operand was unknown is never retried. And operand reads inside `evaluate` need
a throwing `read()` rather than `force`, because the diagnostic re-evaluation in
`explainUnknown` otherwise recurses forever.

Two behaviours regressed and were accepted rather than patched:

- `SelfReferentialWidth.r` (ppat): the width stays unknown instead of falling
  back to the content length.
- `Issue250.r`: `$$Word` peeks read layout positions that are not operands, so a
  stalled peek is never retried.

Rather than leaving the suite red, both are pinned by `KnownFailure.cmake`
tests that require a clean "value is not determined" rejection, and `Issue250`'s
full round-trip test is registered but disabled. Both pinning tests fail when
the defects are fixed, which forces the real assertions back in at that point.
12/12 tests pass.

Follow-up in the same round: `UnknownValue` is now only the query-surface
signal. The graph's internals use `optional` for "not computable yet"
(`read`, `evaluate`), and the re-evaluating `explainUnknown` is gone.

### 2026-10-25: peek dependencies are incidences

The `Issue250` regression is fixed. `UnknownValue` now carries the `SymId` of
the symbol that was queried, `BitSource::readBits` may throw it, and the `CPeek`
branch of `evaluate` turns it into `Journal::addDependency(equation, sym)` — an
incidence that is not an operand — before returning `nullopt`.

One dependency is enough because the bit source stops at the first
undetermined sym: when that sym becomes known, the incidence re-enqueues the
peek's operands; the retry then records the next blocking sym, and so on until
the read completes. The alternative was to collect every sym the walk read, but
the walk cannot read past an unknown one anyway.

`evaluate` now takes an `EquationId` (it needs the equation to record the edge).
`BitSource::readBits` reverted to returning `int32_t` and reports deferral by
exception again. `Issue250` is enabled and its `KnownFailure` pin is gone;
`SelfReferentialWidthKnownFailure` remains. 12/12 tests pass.

### 2026-10-25: string sizes split; ppat fallback in the Rez driver

A string's size is no longer one equation over `[value, declared]`. The declared
width determines the size on its own, so `CDeclaredStringSize` has operands
`[out, declared]` and no content; `CStringSize` keeps `[out, value]` for the
Rez content case; and a string with neither gets no equation at all, leaving the
size to the structural relation. The type moved into the equation payload
(`SimpleType`) instead of a `NodeId`. `declaredStringBits` is now shared by
instantiation (constant widths) and the declared equation.

This gives DeRez a sizing route for declared-width strings it did not have: the
size no longer waits for a content symbol that DeRez never has.

For Rez, `compileResource` now loops after settling: any string whose declared
width is still unknown is given the content equation and loses its `declared`
sym, then the graph is settled again. Rez adds no equations after instantiation
and has no holes, so an unknown at quiescence implies a cycle; no cycle analysis
is needed. Clearing `declared` keeps emission from normalizing against a width
the fallback overrode.

`PPAT` is back in `SymbolicRegressions`, `SelfReferentialWidth.r` and
`KnownFailure.cmake` are gone. 11/11 tests pass.

### 2026-10-25: structural equations moved into instantiation

`buildStructuralEquations` is gone. Every instantiate function now takes the
node's two boundary symbols, so the builder emits `end = start + size` for a
field and `size = end - start` for a sequence as it creates the node.
`instantiateFields` allocates one shared boundary per gap up front (the child
count is static), which preserves the one-symbol-per-boundary rule without a
linking pass. The root anchors moved into `build`.

Arrays cannot pre-allocate: the element count is discovered while consuming the
data stream. Each element therefore gets a fresh trailing boundary, and the last
one is linked to the array's end with a zero-distance equation. A switch case
body is a static field list, so it takes the switch's boundaries directly.

`GraphBuild.{h,cc}` keeps only the equation-construction helpers. The two
`GraphSuite` boundary tests now build through `LayoutBuilder` against parsed
types instead of assembling nodes and calling the removed pass. 11/11 tests
pass; `Dialog`, `SharedLibrary`, and `LauncherIcon` still compile.

### 2026-10-25: the worklist holds equations

The journal now queues equations, not syms. `addEquation` queues the new
equation itself, so an equation with known operands is checked on creation;
`setSym` queues every equation that mentions the sym. A computed value does the
same through `enqueueIncidentEquations`. This removes `enqueue`,
`enqueueOperands`, `enqueueNeighbors`, and `solvesFor`: the evaluator never asks
whether an equation produces a given sym, it evaluates every incident equation
and applies whatever appears.

`evaluateEquation` builds `in` (`const Value*`, `nullptr` = undecided) and a
parallel `out` (`optional<Value>`), calls `tryEvaluate`, and writes results into
unknown syms. `tryEvaluate` is both the `std::visit` dispatcher and the name of
the per-kind overloads; each body fills the slots it can. `CPeek` reports the
sym that blocked it through `UnknownValue`, which `evaluateEquation` records as
a dependency incidence.

`SymState::Failed` is gone: `tryEvaluate` throws `EvalError` with the
equation's location and it escapes `apply` into the driver. Nothing is
attributed to a sym. The forward-only bodies guard on `!in[0]`, so re-checking a
complete equation does nothing until the mismatch check is written.

One test changed meaning: `rejectsTrailingBytes` now expects the round-trip
rejection. With `RootEnd` as a known anchor, `size(root)` equals the resource
size by construction, so the extra byte surfaces as a contradiction (or, now,
the round-trip mismatch) rather than in the size comparison. 11/11 tests pass.

### 2026-10-25: DeRez reads schema-valued fields into the graph

A fixed-width scalar field whose schema supplies a value now has two
definitions for its value symbol: the lowered schema expression and a `CPeek`
of the field's bits at its start for its width. `resourceBits` scopes this to
DeRez, so Rez is untouched. No extra symbol is introduced: the field's value is
the shared `X` of the two sides.

The equation is inert while the value is known, which covers constants and any
expression that resolves first. It becomes observable when equations verify a
complete operand set; that verification is the next step, and it is also what a
field-specific companion to `CPeek` would need in order to apply the field's
value semantics (masking, sign extension) rather than comparing raw bits.

Scope: `boolean`, `byte`, `integer`, `longint`. 11/11 tests pass; a new
`GraphSuite` case checks the second incidence and the resolved value.

### 2026-10-25: field-value checks are bit-faithful

Step 14 attached the field read directly to the value symbol, which compares
raw bits with the schema expression and cannot express Rez's folding rules.
Step 15 replaces that with a separate **stored** symbol per schema-valued
numeric field:

```
stored == CPeek(start, 0, width)
stored == CFieldValue{isUnsigned}[value, width]
```

`value` remains the schema expression, so the two directions meet in `stored`.
`CFieldValue` folds with `signExtend(value & mask, width)`, rejects values
outside Rez's write range, and unfolds with `unsigned` selecting zero extension
instead of sign extension. Width is an operand, so `bitstring[expr]` is covered.
Both directions are allowed; no direction is special-cased by what the other
operand denotes.

`CPeek` now sign-extends the bits it reads in both drivers (the bit sources
return raw bits), which makes Rez and DeRez agree on `$$Word`-style peeks.

Consequences: `DecompileSuite/rejectsRoundTripMismatch` becomes
`rejectsSchemaValueMismatch` because the mismatch is caught during propagation
with "does not match the resource" instead of at the round-trip gate. Still
unverified: strings, `char`, `point`/`rect`, named-value output, and general
verification of the structural kinds. Unfold into a layout-derived schema
expression waits for `CBinary` reversal. 12/12 ctest entries pass.

### 2026-10-25: `CDeclaredWidth` removed

`CDeclaredWidth` was introduced while evaluation was demand-driven: it caught
the cycle error while forcing a self-referential string width and returned
`-1`, so the ppat fallback was a memoized symbol. Propagation removed
`CycleError`, and the fallback is now `Materializer::fallBackUnresolvedString-
Widths`, which adds the content-size equation and clears
`StringFieldData::declared`. What remained was an identity equation whose only
other effect, rejecting a negative width, `declaredStringBits` already performs:
at instantiation for constant widths, and in `CDeclaredStringSize` for symbolic
ones.

`StringFieldData::declared` now holds the width expression's symbol directly (a
constant for `char`, as before). Validation is a property of
`CDeclaredStringSize`, not of a separate symbol. `normalizeString` still reads a
negative declared width as "no declared width"; that is only reachable while the
size equation is still pending, and that equation reports the error before the
graph settles, so no accepted result depends on it. Removed: the
`CDeclaredWidth` variant alternative, its `tryEvaluate` overload, and
`GraphSuite/declaredWidthValidatesAndMemoizes`, replaced by
`GraphSuite/declaredStringSizeValidatesTheWidth`.

### 2026-10-25: final padding is an implicit `align byte`

Resources are byte-granular, so the last byte may be partially filled. That was
previously an invisible gap: `RootEnd` was shared with the last field's end, so
a schema that did not fill its resource was accepted by the size checks and
only the round-trip comparison noticed, and `bitstring[4]` in a one-byte
resource had no place for its four padding bits.

Every schema now ends with an implicit `align byte` field: an
`AlignData{FillUnit::Byte}` node whose size is `CAlignSize{8}` over the content
end, bridging the declared fields' boundary to the root's end. The declared
fields end at a separate `contentEnd`, so the padding is an ordinary link in
the chain: `RootEnd = contentEnd + (8 - contentEnd % 8) % 8`.

This restores `RootEnd` as the root's end symbol in DeRez, making `size(root)`
byte-rounded and equal to the resource size for a well-formed layout. The
padding is root-only; array elements and switch cases are not padded.
`ResourceInstance::rootPadding` records the node, the layout decoder allows the
one extra root child, and the driver rejects nonzero padding bits.
`instantiateFields` is split into `instantiateFieldList` plus the sequence
wrapper so `build` can append the padding to the root's field list.

Trailing bytes are still caught by the round-trip comparison for now, because
equations are not yet checked against known results.
`GraphSuite/boundariesAreSharedBetweenSiblings` includes the padding child,
`GraphSuite/implicitPaddingFillsTheFinalByteInDeRez` covers the 28-to-32-bit
case, and `DecompileSuite/rejectsNonZeroPadding` checks the padding bits.
12/12 ctest entries pass.

### 2026-10-25: the applier checks derived values

`evaluateEquation` no longer ignores an output for an operand that is already
known: it compares the derived value with the known one and throws
`EvalError("contradiction: operand i is ..., but the equation implies ...")` at
the equation's location. The kind bodies lost their `in[0]` guards and the
hand-written comparisons in `CPeek`/`CFieldValue`, so every kind derives
whatever its known operands determine. `CFieldValue` still only unfolds when
the schema supplies no value, because folding is many-to-one and unfolding
must not second-guess a known spelling.

With the implicit padding in place, this makes `end = start + size` on the
padding node a real check: trailing bytes and too-short resources now
contradict it instead of waiting for the round-trip comparison. The ppat
fallback keeps working because the declared and content-derived string sizes
agree, so comparing them is a tautology rather than a false contradiction.

Deriving other operands (Add/Sub inversion, `CUnary` involution) is the next
step and stays out of this change. 12/12 ctest entries pass.

### 2026-10-25: Add/Sub and unary inversion

`CBinary` now solves Add and Sub for any operand, and `CUnary` derives its
input from its output (Neg and Complement are involutions). The other binary
operators stay forward-only: Mul, Div, shifts, bitwise And/Or, Concat, and the
comparisons are either not injective or not invertible. Inverted values go
through the same applier check, so the inverse directions need no separate
verification code; a disagreement with a known operand is a contradiction.

This closes the length-field gap. `{ integer = End - Start; Start: string;
End: }` now decodes: the stored integer unfolds into the value, Sub inversion
derives `End`, Add inversion flows through the label-reference copy to the
string's end boundary, and one more Add inversion gives the string's size.
`DecompileSuite/decodeLengthFieldBeforeVariableString` covers the positive
case and `rejectsLengthBeyondTheResourceEnd` checks that a length past the
resource end contradicts the padding relation. `GraphSuite/binaryAndUnary
EquationsAreInvertible` covers each operand direction.

`CAlignSize` remains non-invertible, so `RootEnd` alone does not determine the
content end; end-derived positions have to come from the declared fields. The
`$$CountOf` count map is still materialised at lowering time and is not a
symbol, so arrays and counts are unchanged. 12/12 ctest entries pass.

### 2026-10-25: multiplication inversion

`CBinary` Mul derives an unknown factor from the product and the other factor
when the division is exact: `6 = a * 3` gives `a = 2`. The reverse direction
assumes the original product did not overflow and that the quotient fits the
32-bit range. A non-exact quotient, a zero factor, or an unrepresentable
quotient derives nothing rather than failing.

Unlike Add/Sub and the unary operations, this inverse is a guess, not a law, so
it runs only while the target factor is unknown and is never used to check a
known one. The distinction matters: a wrapped product such as
`65536 * 65536 == 0` is a legal forward computation (fixture `E019`), and
comparing the mathematical quotient of 0 by 65536 against the known factor
would have rejected it. The forward direction remains the check.

Division inversion is not implemented; `(End - Start) / 8` still cannot be
reversed. `GraphSuite/multiplicationIsInvertibleOnlyForExactProducts` covers
the exact, non-exact, and zero-factor cases. 12/12 ctest entries pass.

### 2026-10-25: string prefixes, cstring terminators, warnings

Apple probes showed that a declared string width is the content area and that
a pstring/wstring prefix stores the logical length: `pstring[5] = "abc"`
emits `03 61 62 63 00 00`, not `05 ...`. `normalizeString` now returns the
emitted bytes, the logical length, and the truncation facts; emission writes
the prefix from the logical length and pads the content to the declared area.

`pstring[5] = ""` confirmed that the prefix is 0 while the field still occupies
its declared six bytes, and `wstring[5] = "abc"` confirmed the same with a
16-bit prefix.

The same probes corrected the cstring rule. A `cstring[n]` field is n bytes;
the content is truncated to n and a NUL is appended only when the content is
shorter than n. If it fills the field exactly, there is no terminator and Rez
warns. That changes `Step1b`'s `cstring[2] = "abc"` fixture from `61 00` to
`61 62`.

Truncation now produces Apple's warnings (Pascal/Word/String/C string too
large, and a missing cstring terminator). Diagnostics already carried a
severity, but `RezWorld::problem` marked every diagnostic as an error, so a
warning would have failed the compile and suppressed the output; it now only
does so for severity >= error. New fixtures `S001`-`S014` in
`TypeSystemRegressions` cover the byte table and the warning texts. 12/12 ctest
entries pass.

### 2026-10-25: string fields in typed DeRez output

`Format.cc::formatSimpleItem` had no string branch: any `StringLit` for a
non-char field threw "expected an integer value", so even a plain string that
decoded successfully forced the `data` fallback. It now formats
`string`/`pstring`/`wstring`/`cstring` values as string literals (or `$"..."`
when `AttrHex` is set), reusing the existing escaping. This is the precondition
for all string decoding; it changed no bytes. `DecompileSuite/typedStringOutput`
and `typedHexStringOutput` cover plain and hex strings. 12/12 ctest entries
pass.

### 2026-10-25: declared-width pstring/wstring decoding

The layout decoder rejected every string type except plain `String`. A declared
width already gives the field size through `CDeclaredStringSize`, so pstring
and wstring need no new equation: the decoder reads the 8/16-bit prefix at the
field start, clamps it to the declared content area, reads that many bytes, and
emits the logical string. A prefix of 0 and the `pstring[5] = ""` case work; a
prefix larger than the declared width is clamped, matching Apple, rather than
rejected.

`DecompileSuite/decodePString` and `decodeWString` cover the normal and padded
cases. Undeclared pstrings still fall back to `data` because their size has no
equation yet; `rejectsStringField` became `rejectsCStringField`, which is the
remaining unsupported type. 12/12 ctest entries pass.

### 2026-10-25: undeclared pstring/wstring are sized from their prefix

A `pstring`/`wstring` without a declared width had no size equation in DeRez,
so it fell back to `data`. The prefix at the field's start is enough to size it,
and it is available in DeRez as soon as the start position is known. The new
`CPrefixedStringSize{SimpleType}` equation has operands `[out, start]`; `out`
is `(prefix + prefixBits/8) * 8`, where the prefix is a peek at `start`. It is
the third sizing route, alongside declared width and content, and it is
DeRez-only: in Rez the content already gives the size and the prefix is
computed, not read.

Instantiation stays a chain of mutually exclusive cases, in priority order:
constant width, declared width (`CDeclaredStringSize`), DeRez prefix
(`CPrefixedStringSize`), Rez content (`CStringSize`), and finally a bare size
sym. Rez never reaches the prefix case because its content sym is always known
there; the `resourceBits` guard makes that explicit.

`DecompileSuite/decodeUndeclaredPString` and `decodeUndeclaredWString` cover the
new route, and `GraphSuite/prefixedStringSizeReadsThePrefix` checks both prefix
widths. `VARI` in `DeRezStep3` is `pstring;`, so it now decodes as a typed
resource (`{"hi"}`) instead of `data`; the fixture and its expectations were
updated. `cstring` remains the only string type without a DeRez sizing route.
12/12 ctest entries pass.

### 2026-10-26: cstring decoding, and filenames interned in the world

Apple's DeRez behavior for cstrings was probed before implementing this, because
the existing notes disagreed about embedded NULs. The rule is split by whether a
width is declared:

- **Declared** `cstring[n]`: the width is the whole content area. DeRez reads all
  n bytes and strips *trailing* NULs only. Embedded NULs are content, so
  `cstring[5]` over `61 00 62 00 00` prints `"a\0x00b"`, not `"a"`.
- **Undeclared** `cstring`: the field ends at its first NUL, terminator included.

Sizing follows the same split. A declared width already has a route in both
drivers (constant, or `CDeclaredStringSize`). Undeclared is new:
`CScannedStringSize{limitBits}` with operands `[out, start]` scans from the
field's start for the first NUL and derives the size from it. The field's own
end cannot be the scan bound — deriving that is the point of the equation, and
using it makes the cycle deadlock — so the payload carries the resource end.
That is the pragmatic bound the earlier notes anticipated. A later field's NUL
cannot come before the cstring's own terminator, so it cannot shorten the field
wrongly; a size that leaves the rest of the layout unfilled contradicts the
structural equations, and no NUL at all is an error, which falls back to `data`
(exactly what Apple does when a field follows). As the last field Apple instead
drops the final byte and prints it as content; we fail the scan and fall back to
`data`, which the round-trip oracle would reject anyway.

Decoding reads `sizeOf(node)` and strips trailing NULs in one path for both
routes: for an undeclared field the size ends at the terminator, so stripping
removes exactly that; for a declared field it removes the padding and keeps
embedded NULs.

The new `cstring[2] = "ab"` test exposed a latent lifetime bug: `yy::location`
holds a `const std::string*` to the lexer's `curFile`, so any diagnostic
formatted after the lexer was destroyed read freed memory. The first such case
was the missing-terminator warning during the round-trip compile. Filenames are
now interned in `RezWorld` (`internFilename`, a `std::set` so the interning per
token does not grow), and locations point at those stable strings.

Coverage: `DecompileSuite/decodeCString` (padding), `decodeCStringKeepsEmbeddedNul`,
`decodeCStringWithoutRoomForTerminator` (which now also covers the warning path),
`decodeUndeclaredCString`, and `rejectsUndeclaredCStringWithoutTerminator`.
`GraphSuite/scannedStringSizeStopsAtTheTerminator` and
`scannedStringSizeNeedsATerminator` cover the equation; `rejectsCStringField` is
gone. `DeRezStep3` gained `CSTR` (`cstring[6]`) and `VARC` (`cstring;`), both of
which decode and round-trip. 12/12 ctest entries pass.

### 2026-10-26: division inversion

`CBinary{Div}` now derives its dividend. The inverse is a guess, exactly like
Mul's: `quotient * divisor` is only one of the dividends that truncate to the
quotient, so the direction assumes the original division was exact. It runs
only while the dividend is unknown, never to check or replace a known one, and
the candidate is confirmed by dividing it back. The product is computed in 64
bits and must fit 32, which is the no-overflow assumption; a zero divisor
produces nothing. A divisor is never derived, because many values produce the
same quotient, and it cannot be: only the dividend has a unique answer under the
exactness assumption.

This makes `{ integer = (End - Start) / 8; Start: string; End; }` decode: the
stored 3 gives `End - Start = 24` through the inverse, and the existing Sub
inversion then fixes both labels. Apple's DeRez falls back to `data` for this
schema with two forward labels, so this is a deliberate capability difference,
not a parity target. `DecompileSuite/decodeDividedLengthField` covers it.

`GraphSuite/divisionInvertsOnlyTheDividend` covers the dividend direction, a
divisor that must stay unknown, division by zero, and a known dividend that is
not replaced by the guess. That last case is order-sensitive: equations are
evaluated LIFO, so a guess can fire before a constant that defines the same sym
(either kind of inversion has this property). The test settles the dividend with
a separate `apply` so it exercises the `!in[1]` gate rather than evaluation
order.

12/12 ctest entries pass.

### 2026-10-26: `--force-byte-alignment` defers alignment reversal

A plain `string` as the last field has no size equation of its own, so its end
would have to come from reversing the implicit trailing `align byte`.
`CAlignSize` is not invertible (many starts share one pad), so that is a real
missing piece, not a special case to work around. Rather than implement
right-anchoring through alignment now, `DeRez --force-byte-alignment` drops the
implicit padding node entirely: the declared fields end at the resource end, and
a trailing plain string is sized from it. The flag asserts that the schema fills
the resource exactly, so it also trades the padding check for a direct
contradiction when there are unclaimed bytes.

`LayoutBuilder` takes the option as a constructor argument and branches before
the padding node is created; `rootPadding` stays invalid and both consumers
(`decodeFields`, the driver's padding check) already tolerate that or were
adjusted to. The trade-off is explicit: a fixed-size last field must now end
exactly at the resource end, so a schema ending mid-byte is rejected instead of
zero-padded.

A trailing plain string is also the case the deferred item 5 was about; it is
now "a consequence of right-anchoring", exercised only behind the flag rather
than implemented as a driver special case.

Coverage: `LayoutBuilderSuite/noImplicitPaddingWhenTheEndIsByteAligned`,
`DecompileSuite/trailingPlainStringNeedsByteAlignedEnd` (fails closed by
default, decodes with the flag), `byteAlignedEndRejectsUnclaimedBytes` and
`byteAlignedEndRejectsTrailingPadding` (the trade-off: a 4-bit field no longer
absorbs the rest of its byte), plus an end-to-end `TAIL` resource in
`DeRezStep3` that falls back to `data` by default and decodes under the flag.
12/12 ctest entries pass.

### 2026-10-26: switch moves, and the first search loop

DeRez now fills switch holes by search. `decodeResource` builds, then loops:
settle, collect the alternatives of every decision, apply one, settle again,
and recurse; a contradiction rolls the branch back and the next alternative is
tried. A decision with one alternative (and a complete enumeration) is safe and
uses no choice frame, so a failure below it fails the enclosing decision. The
budget is `maxSearchBranches = 4096`; only tentative moves count.

No key field is read. The corpus convention is that each branch declares its
key as a constant-valued field (`key bitstring[7] = 1;`), so a wrong branch
contradicts `CFieldValue` against the stored bits during the settle that
follows the move and is rolled back. A same-size pair of branches therefore
still selects correctly, which is how `decodeSwitchPicksTheBranchWhoseKey
Matches` is written. `AttrKey` stays unused.

Two rollback bugs surfaced by making failures routine:

- `GraphEvaluator::apply` left its remaining worklist behind when an evaluation
  threw, so the next settle could evaluate equation ids that rollback had
  truncated. It now clears the worklist and rethrows.
- `Journal::rollback` called `pending.resize(target.pending)`, which could grow
  the list with invalid ids because `takePendingEquations()` moves it out. It
  now truncates only, and the loop establishes the necessary invariant: settle
  before checkpointing, so nothing is pending at a checkpoint.

Both are pinned by `GraphSuite/applyDropsQueuedWorkAfterAFailure` and
`JournalSuite/rollbackDoesNotResurrectTakenPendingWork`.

Shape:

- `LayoutBuilder::instantiateSwitchCase` instantiates a case body on the hole's
  boundaries, lowers its expressions, and restores the pending list on every
  exit so a rolled-back move leaves no stale targets.
- `replaceChild` (free function next to the builder) rewrites the parent's
  journaled child run. The replaced hole node and its size equation stay
  behind, unreferenced and consistent.
- `SequenceData::caseIndex` records the selected branch; it is the one piece of
  instance state the decoder needs and it composes with nesting.
- `LayoutDecoder::decodeSwitch` decodes the case's fields against the case node
  and emits a `DataItemKind::Case` (tag plus body). `formatTypedResource` now
  walks field lists recursively and renders a case as `tag { ... }`, matching
  the parser's resource syntax.
- `executeMove` copies the hole's boundaries and field id *before*
  instantiating, because node allocation reallocates the arena.

The search has no per-branch error message. A failure from one branch says
nothing about why the resource cannot be decoded, so `run()` only reports that
no interpretation was found; the driver turns that into the `data` fallback
without claiming anything about switches. The input size limit is gone too:
`decodeResource` takes no `maxBytes`, does no size checks, and leaves
`ResourceInstance::maxBits` at the format bound (`maxResourceBits`, the 24-bit
size field), because nothing larger can arrive. Safe moves no longer count
against the budget either; only tentative branches do.

Coverage: `DecompileSuite/decodeSwitchPicksTheBranchWhoseKeyMatches`
(same-size branches, first candidate must be rolled back),
`decodeSwitchUsesTheBranchThatFits` (size disambiguates), `decodeNestedSwitch`,
`decodeEmptySwitchCase`, and `rejectsSwitchWithoutAFittingBranch`. The two
rollback fixes are pinned by `GraphSuite/applyDropsQueuedWorkAfterAFailure` and
`JournalSuite/rollbackDoesNotResurrectTakenPendingWork`. `DeRezStep3` gained an
`SWCH` resource that decodes and round-trips. 12/12 ctest entries pass.

### 2026-10-26: the reconstruction is the terminal test of a branch

"No moves left" was treated as "layout complete", which is wrong: an array hole
is a hole with no moves, so a layout can be move-free and still incomplete. The
decoder is now part of the search: at a terminal state `Search::run` attempts
the reconstruction and returns an `optional<DataId>`. An incomplete layout or a
contradiction is a failure of that branch, exactly like a failed move, so the
search backtracks and tries another combination. Only when no combination
yields a complete tree does the driver fall back to `data`.

The decoder appends compounds to the program's data pool, so each attempt
snapshots the pool size and truncates back to it on failure; only the surviving
tree stays. `LayoutDecoder::decode` clears its error state per attempt now that
it is called more than once.

The recompilation check stays outside the search. It is a safety net: a mismatch
means a decoded tree that recompiles differently, which indicates a bug or an
obscure corner rather than one wrong decision, so it is a whole-resource
fallback instead of a backtrack point. The padding check likewise stays outside;
the implicit trailing `align byte` is outside the switch, so no branch choice
can change it.

The per-branch failure message is gone with it: `rejectsUnsupportedArray` now
checks the generic "no interpretation of the resource was found" rather than an
"array" message from one branch.

Coverage: `decodeSwitchBacktracksOutOfAnIncompleteBranch` (two branches match
the key, the first leaves an array hole, and the second must win) and
`failedDecodeLeavesTheDataPoolUntouched` (the point decoded before the array
stopped the attempt is truncated away). 12/12 ctest entries pass.

### 2026-10-26: choices are descriptors, not alternative lists

The search no longer materialises a move list per decision. A decision is a
`Choice`: the shared fields `count` (the total number of alternatives, not the
remaining ones) and `exhaustive` (whether they are all the alternatives that
exist), plus a payload variant whose alternative names the kind. A concrete
move is then `(choice, index)`, which is why `Move` disappeared as a type.

Safe is derived, not stored: `exhaustive && count == 1`. Keeping `count` as the
total is what makes that stable — if it shrank as alternatives failed, the last
remaining alternative would flip to safe, which is wrong; it was never safe to
take earlier, even though its failure now ends the decision.

The scan walks the layout once and separates decisions into safe and tentative
without enumerating alternatives; `execute(choice, index)` reads the one it is
given. The loop settles, applies every safe choice from the scan (re-checking
each), rescans while anything was applied, and then picks a tentative choice by
priority with document order breaking ties. Alternatives are tried in order
with a checkpoint and rollback each. After an accepted move the loop rescans
rather than reusing a stale list.

`replaceChild` now detaches the replaced hole by clearing its `parent`
(journaled), and `isViable` reads that. With a full rescan after every accepted
move the check cannot fail yet; it is the mechanism the deferred enqueue path
will rely on.

Postponed, and recorded here so the shape is not read as complete: the enqueue
mechanism; non-exhaustive choices (an exhausted enumeration must not fail the
branch, needs a tried-set that survives candidate rollback); ordering and
budgets for those; a stable identity for a choice; and skipping a non-viable
choice at pick time instead of rescanning.

Coverage: `decodeSafeChoicesBeforeBranching` (two single-case switches applied
as a safe batch, then one branching decision),
`rejectsWhenEveryAlternativeFails` (a complete set that fails wholesale reports
the generic message), and `GraphSuite/replacingAHoleDetachesIt` (the hole loses
its parent and rollback restores it). 12/12 ctest entries pass.

### 2026-10-28: DeRez embeds diagnostics as comments

`decodeResource` now keeps the best-effort decoded body on every failure that
produced one, instead of only on success, and records a round-trip mismatch as
`DecodeMismatch`: first differing byte and bit (bit 0 = most significant), both
byte-string sizes, and bounded hex windows starting at the difference. The
mismatch is diagnostic only; it still falls back to `data` as a whole resource
and never backtracks.

`--debug-comments` (`-d`) turns that into Rez `//` comments immediately before
the `data` statement: the error, the decoded `resource` text when a body
exists, and the mismatch detail. `formatCommentBlock` and
`formatDecodeComments` implement this in the shared formatter; the former is
generic, the latter knows about `DecodeResult`. `-v` continues to print the
error to standard error independently, and the default output is unchanged.
`Rez/Test/DeRezStep3.cmake` asserts the comment for a known fallback, reparses
the commented output, and checks that unflagged output has no comments.

Coverage: `FormatSuite/commentBlock`; `roundTripMismatchIsReported` (a
`pstring[3]` whose stored prefix is too large), `decodeCommentsWithoutDecodedBody`
(no body to show), and `successfulDecodeHasNoComments`. 12/12 ctest entries
pass.

### 2026-10-28: DeRez reports the failure location

`DecodeResult` now carries the `EvalError::location` of the operation that
failed, and both `-v` and `--debug-comments` prefix the message with
`file:line:column` via the new `formatLocation` in `Diagnostic`. The location
stays out of the message text, matching the `EvalError` contract and the Rez
diagnostic format.

A default `yy::location` is `1:1` with no filename, not `0:0`, so
`formatLocation` treats a missing filename as "no position". This matters for
synthetic nodes and for failures that never had a location: no interpretation
found, round-trip mismatch, and compile failure stay unprefixed.
`LayoutDecoder::fail` uses the same formatter instead of its own bare
line/column prefix (and its stale warning about dangling filenames is gone;
filenames are interned in `RezWorld`).

The applier's message still names an operand index rather than describing the
relation; that is deliberate for this round.

Coverage: `rejectsSchemaValueMismatch` asserts the contradiction carries the
field's source line and that the comment starts with the formatted location;
`decodeCommentsWithoutDecodedBody` asserts a failure without a location has no
prefix. 12/12 ctest entries pass.

## Decisions and constraints

These decisions apply to the current plan and should be revisited explicitly
if they change.

1. **Scope**: shared core plus a minimal DeRez. Milestone 0 (data-only DeRez)
   and Milestone 1 (symbolic Rez core) are done. The current plan covers only
   Steps 1–5.
2. **Compatibility target**: our own corpus for now — universal RIncludes,
   `Samples/**/*.r`, `LaunchAPPL/Server/*.r`, `libretro/*.r`. Full language
   coverage is later.
3. **Exceed Apple where the model naturally allows it**: forward `$$CountOf`
   in Rez, pre-array general label-difference equations in DeRez, and Rez cases
   that need more than two passes. Add/Sub inversion now lets DeRez solve
   label differences (Step 17); forward `$$CountOf` and multi-pass Rez remain
   future work.
4. **Command-line compatibility with Apple is a non-goal.**
5. **Preprocessor**: keep Boost.Wave and accept its differences; do not
   reimplement a case-insensitive C preprocessor by hand.
6. **Parser changes are acceptable**: structured resource bodies preserving
   comma/semicolon semantics, `cstring`, keyword/identifier fixes, and a
   Rez/DeRez mode. The parser may stay a superset of Apple's syntax.
7. **Sample files are normalized to Apple syntax** where they relied on the
   superset, so they can be used as differential-test inputs. Done in
   `0d1a863613`.
8. **Testing oracle**: `ssh virtualtiger` reaches a Mac OS X 10.4 emulator
   with Apple's `/Developer/Tools/Rez` and `DeRez`. Write only under
   `~/RezExperiments/`.
9. **Cycles**: self-referential string lengths fall back to content length in
   Rez; DeRez emits `data`. Never silently use zero.
10. **DeRez model**: labels and label differences are dependency-graph nodes;
    begin/end-of-resource labels are implicit; `$$CountOf` equations constrain
    pre- or post-array label differences. This is the target architecture; the
    current plan does not implement the solver.
11. **Size limit**: default maximum resource size is 16 MB, with a clear
    diagnostic and an override for experimentation.
12. **Design style**: data-oriented types, arenas, and tagged IDs are
    accepted.
13. **Unsupported-feature summaries** are in the language notes. All are
    deferrable; none needs to be in the current plan.
14. **DeRez equation solving is split into model and solver.** Step 7 settles
    the model: `Sym` is a value, equations are separate immutable objects in a
    bipartite graph, and `tryEvaluate` solves an equation's first operand.
    Algebra (inversion, interval domains, single-unknown solving) and bounded
    search remain postponed; Steps 6 and 7 need only start-position
    derivation.
15. **C++20** is the required standard. Done in `c4310bf8b4`.
16. **Node representation**: a kind-specific payload `std::variant` inside
    the common `Node`, with the common layout header inlined into `Node`
    rather than a separate header struct. `kind` is derived from the payload;
    `simpleType`, attributes, width, and value live only in the field
    payloads. Holes are payload alternatives in the same `NodeArena`; there is
    no separate hole arena and no stored `HoleId` on every node.
17. **Propagation, not forcing.** There is no separate forcing stage and none
    is planned: the equation graph is the propagation stage. Adding an
    equation enqueues it, deriving a value enqueues that symbol's other
    equations, and `settle` runs the worklist to a fixpoint. The data-tree
    attempt only reads what the graph already knows, so "which checks belong
    in a separate pass" is not a pending question.

## Deferred and future work (unplanned)

### General typed DeRez beyond Step 6

Step 6 covered the fixed-size straight-line case. The layout-first driver has
since learned anchored reads, expression inversion, variable-length strings,
arrays and switches with bounded search, and reading the data tree back out.
What is still unplanned or missing:

- an equation with more than one unknown: `tryEvaluate` derives nothing then,
  and such layouts fall back to `data`;
- arrays realized from the back, and the symbolic label keys they need;
- symbolic or non-constant subscripts: label and count keys are built from
  concrete `int32_t` path components, and an explicit subscript such as
  `$$CountOf(A[2])` or `foo[2]` is constant-folded when it is lowered, so
  `$$CountOf(A[i])` with a symbolic `i` cannot be lowered and `$$ArrayIndex`
  lowers to a constant taken from the scope. Nested arrays work as long as
  every index is concrete;
- memoization: discarded until further notice;
- out-of-order assembly (reading trailing fields before emitting source-order
  output);
- DeRez output validation across the full corpus.

### Language and front-end coverage

- `decimal`/`octal` display and the full escape set;
- logical operators `!`, `&&`, `||` if needed by future input;
- `$$PackedSize` evaluation in DeRez (PackBits);
- `$$ResourceSize`, `$$Resource`, `$$Format`;
- date/time variables and `$$Shell`;
- `include`, `read`, `change`, `delete`;
- broader keyword/identifier coverage beyond the 80-header corpus;
- resource IDs/names evaluated in a proper constant context.

Step 1b closed the parser gaps needed for the 80 type headers. The remaining
items are broader language/feature coverage, not blockers for typed DeRez
beyond what the corpus requires.

### CLI and tooling

- data-fork output and other options only if a concrete workflow needs them;
- `--dump-ir` / `--trace-expr` diagnostics;
- performance and memory limits in the test harness.

Apple-compatible option names and single-dash aliases are a non-goal.

### Postponed

- **Step 2a-ii: `Rizz` source formatter.** It needs a lossless
  token/trivia layer over raw source and is not required by DeRez. The design
  is recorded above; implementation is postponed until the decoder milestone
  no longer depends on it.

### Discarded until further notice

- **Memoization on `(schema node, bit position)`.** Considered as a way to stop
  the search from re-decoding the same schema node at the same bit offset along
  different branches. Discarded: the key does not capture the rest of the
  layout state (which labels and counts exist, what the neighbours constrain),
  and the journal has no memo table that a rollback could invalidate. The
  branch budget bounds the search instead.

### Explicitly unplanned

- per-type DeRez hacks;
- MENU's open-ended item array as a special case;
- Apple DeRez output parity;
- solving every legacy schema by accumulating exceptions.

## Verification status

At the end of Milestone 1:

- `RezUnitTests`, `DeRezRoundTrip`, `Issue250`, and `SymbolicRegressions`
  passed.
- The symbolic core and the legacy compiler produced byte-identical resource
  forks for the sample corpus listed under Milestone 1.
- The `Retro68APPL.r` template produced a resource fork byte-identical to the
  existing HelloWorld application resource fork.
- Issue #250 `FONT` compiles to the Apple-verified `Offset = 192`.

At the end of Step 4:

- `ctest` passes 11/11 (`RezUnitTests`, `RezFormatTests`,
  `RezDecompileTests`, `RezEvalTests`, `DeRezRoundTrip`, `DeRezStep1`,
  `Step1b`, `DeRezStep3`, `RIncludesParse`, `Issue250`,
  `SymbolicRegressions`).
- Universal RIncludes parse 80/80; `SIOW.r` is exempt by design.
- Step 3 emits typed resources for the fixed-size subset and falls back to
  `data` for everything else.
- Rez and DeRez evaluate expressions through one `ExprEvaluator`.
- Step 2a-ii (`Rizz`) remains postponed.

At the end of Step 10:

- `ctest` passes 12/12, including `Issue250` and `SymbolicRegressions`.
- Peek dependencies are recorded as incidences; forward peeks compile and
  round-trip again.
- The ppat case is still rejected, pinned by a known-failure test.

At the end of Step 11:

- `ctest` passes 11/11, including `SymbolicRegressions` with `PPAT`.
- The ppat idiom falls back to the content length; no defect is pinned any
  more.
- Declared-width string sizes no longer depend on content, so DeRez has a
  sizing route for them once positions resolve.
- Everything else compiles and round-trips as before.

At the end of Step 12:

- `ctest` passes 11/11.
- Boundary assignment happens during instantiation; `buildStructuralEquations`
  no longer exists.
- `Dialog`, `SharedLibrary`, and `LauncherIcon` still compile.

At the end of Step 13:

- `ctest` passes 11/11.
- The journal queues equations; `setSym` expands to the sym's incident
  equations.
- One `tryEvaluate` overload per equation kind, with the dispatcher sharing the
  name and contract; no `solvesFor`, no `Failed`.
- `Dialog`, `SharedLibrary`, and `LauncherIcon` still compile.

At the end of Step 14:

- `ctest` passes 11/11.
- Schema-valued fixed-width scalar fields in DeRez carry a second definition of
  their value, read from the resource.
- Verification of complete equations is the next step; until then the second
  definition is inert.

At the end of Step 15:

- `ctest` passes 12/12.
- A schema-valued numeric field in DeRez relates its schema value to the
  resource bits through `CFieldValue`, so a mismatch is an `EvalError` during
  propagation rather than a round-trip failure.
- Both spellings of a bit pattern are accepted, `unsigned` controls unfolding,
  and out-of-range schema values are rejected with Rez's message.
- `CPeek` sign-extends in both drivers; bit sources return raw bits.

At the end of Step 16:

- `ctest` passes 12/12.
- A derived value for an already-known operand is compared with it, so every
  equation kind is checked, not just the field-value pair.
- A contradiction reports `contradiction: operand i is X, but the equation
  implies Y` at the equation's location.
- Trailing bytes and too-short resources fail through the implicit padding's
  `end = start + size` relation.

At the end of Step 17:

- `ctest` passes 12/12.
- Add and Sub derive any of their three operands; Neg and Complement derive
  their input.
- A leading length field can size a following variable string through forward
  labels: `{ integer = End - Start; Start: string; End: }` decodes.
- A length that would put the string past the resource end is a contradiction.
- `CAlignSize` is not invertible; solving from `RootEnd` through the implicit
  padding is still not possible.

At the end of Step 18:

- `ctest` passes 12/12.
- An unknown factor of Mul is derived when the product is an exact multiple of
  the other factor and the quotient is representable.
- A non-exact product, a zero factor, or an unrepresentable quotient stalls
  instead of deriving.
- The reverse direction never rejects a known factor, so wrapped products still
  compile (`E019`).

At the end of Step 19:

- `ctest` passes 12/12.
- `pstring[5] = "abc"` emits prefix 3, not 5; `wstring` prefixes are the
  logical length as a 16-bit value.
- A cstring terminator is written only when the content leaves room for it.
- Truncation and a missing cstring terminator produce Apple-style warnings, and
  warnings do not fail the compile or suppress the output.

At the end of Step 20:

- `ctest` passes 12/12.
- A decoded plain or hex string is printed as a `resource` statement instead of
  falling back to `data`.

At the end of Step 21:

- `ctest` passes 12/12.
- A `pstring` or `wstring` with a declared width decodes from its prefix and is
  clamped to the declared content area.
- A prefix larger than the declared width is clamped, not rejected.

At the end of Step 22:

- `ctest` passes 12/12.
- An undeclared `pstring`/`wstring` decodes: `CPrefixedStringSize` derives its
  size from the prefix at the field's start.
- `VARI` in the Step 3 fixture decodes as a typed resource.
- `cstring` is the only remaining string type with no DeRez sizing route.

At the end of Step 23:

- `ctest` passes 12/12.
- A `cstring` decodes in both forms: a declared width reads the whole content
  area and strips trailing NULs (embedded NULs survive), and an undeclared one
  is sized by `CScannedStringSize` from its first NUL.
- A cstring with no terminator before the resource end falls back to `data`,
  matching Apple when a field follows.
- Filenames are interned in `RezWorld`, so a diagnostic formatted after the
  lexer is gone no longer reads freed memory.
- `CSTR` and `VARC` in the Step 3 fixture decode and round-trip.

At the end of Step 24:

- `ctest` passes 12/12.
- Division derives its dividend from an exact product and confirms it by
  dividing back; the divisor is never derived.
- A known dividend is never replaced by the guess.
- `{ integer = (End - Start) / 8; Start: string; End; }` decodes, which Apple
  falls back to `data` for.

At the end of Step 25:

- `ctest` passes 12/12.
- `DeRez --force-byte-alignment` omits the implicit trailing `align byte`, so a
  schema ending in a plain `string` decodes by taking the field's end from the
  resource end.
- Without the flag the same schema still falls back to `data`, and the padding
  check still runs.
- Unclaimed bytes under the flag contradict the last field's size instead of
  being accepted, and a schema ending mid-byte is rejected rather than
  zero-padded.

At the end of Step 26:

- `ctest` passes 12/12.
- A switch decodes by trying its cases; the branch whose key constant matches
  the stored bits is the one that survives the settle.
- A wrong first candidate is rolled back and the next is tried; nested switches
  and empty case bodies work.
- A switch with no fitting branch falls back to `data`.
- The selected branch is recorded on the layout node and printed as
  `tag { ... }`, and the result recompiles byte-identically.
- When no moves remain, the search reconstructs the data tree; an incomplete
  layout is a branch failure, so a branch that leaves an unsupported construct
  can be backtracked out of.
- Safe choices from one scan are applied as a batch before any tentative choice
  is taken, and the scan does not materialise a decision's alternatives.
- A replaced hole is detached (its `parent` is cleared, journaled), and rollback
  restores it.
- A failed reconstruction leaves the program's data pool at its previous size.
- `GraphEvaluator::apply` and `Journal::rollback` are safe to use with repeated
  failure/rollback cycles; both are covered by regression tests.
