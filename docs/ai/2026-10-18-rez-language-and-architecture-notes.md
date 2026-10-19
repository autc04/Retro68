# Rez / DeRez: language notes and architecture analysis

Date: 2026-10-18
Author: Zed (research notes for Wolfgang)
Status: analysis only; no code changed.

Scope: the `Rez` implementation in `Rez/`, the language it implements, the
data/type corpus under `build/toolchain/universal/RIncludes`, `Samples/*/*.r`,
`LaunchAPPL/Server/*.r`, and GitHub issue
[autc04/Retro68#250](https://github.com/autc04/Retro68/issues/250) ("Rez gets
stuck compiling FONT").

Confidence note: statements about the *current* implementation were verified by
reading the code and running the host `Rez` binary. Statements about *Apple's*
original Rez/DeRez internals are inferred from the manual or from observed
needs of the universal RIncludes; where an inference matters it is marked as
such or turned into an open question in §10.

The purpose of this document is to preserve the understanding needed for a
possible architectural rewrite of Rez and for a future DeRez. It records:

- what the Rez language actually is (semantics, not just syntax),
- what the current implementation does and where it breaks,
- a precise analysis of issue #250,
- the corpus of real-world type definitions/data that a rewrite must handle,
- a concrete design sketch for a tree/symbol/dependency-graph based engine
  that works for both Rez and DeRez,
- open questions.

---

## 0. TL;DR

- Rez is not a normal byte serializer. It is a **bit-level, data-dependent
  serialization language**. The size of a field/array/string may depend on
  values read from the resource itself (`$$Word`, `$$Long`, `$$BitField`,
  `$$PackedSize`), on labels (bit offsets), and on `$$CountOf` /
  `$$ArrayIndex`.
- The current implementation is a **fixed two-pass streaming compiler** over a
  flat bit buffer plus a mutable `label -> bit offset` map. In pass 1 all
  identifier/label lookups evaluate to `0`; pass 2 reuses pass-1 offsets for
  forward references. There is no dependency tracking, no fixed-point
  iteration, no cycle detection, and no sanity bound on computed sizes.
- Issue #250 is an immediate consequence: in the `FONT` type, pass 1 computes
  the bitmap `hex string` length as
  `(0x9000 << 1) * 0x9000 = 2,717,908,992` bytes because `RowWords` and
  `Height` (labels used as arguments to `$$Word`) evaluate to `0` and
  `$$Word(0)` reads the font flags word. `compileString()` then tries to pad a
  288-byte string to ~2.72 GB and write it bit by bit. Under a memory limit it
  fails with `bad_alloc` (`Rez` prints "unknown error"); without a limit it
  hangs/OOMs.
- The proposed direction (symbolic layout tree + lazy dependency graph,
  never coercing unknown to 0, materializing once) is sound. In fact a lazy
  graph subsumes both Rez (structure known from input, sizes/values unknown)
  and DeRez (content known from the blob, structure unknown).
- The hardest *new* problems are on the DeRez side: inverting `$$CountOf`
  relations, choosing switch cases via `key`, and resolving open-ended arrays.
  A deterministic decoder plus bounded backtracking and a `data` statement
  fallback is the pragmatic plan.
- Agreed plan (2026-10-18): shared core + minimal DeRez. The **first**
  deliverable is a data-only DeRez that round-trips byte-for-byte, then typed
  decompilation. Compatibility target is our own corpus; CLI compatibility
  with Apple is a non-goal. Mac OS X 10.4 emulator (`ssh virtualtiger`) is
  available for differential tests (see §9.4).
- Other agreed constraints: default max resource size **16 MB** (classic
  resource-file limit); exceed Apple where our model naturally allows it
  (pre-array general label-difference equations); prefer data-oriented types,
  with the concrete shapes in §7.9 to review first; normalise our sample files
  to Apple syntax while Rez keeps accepting the superset.
- A minimal patch to the existing two-pass compiler (resolve already-defined
  labels in pass 1, keep unknowns symbolic, add size caps) would fix this
  particular bug, but not the class of bugs, and would not give us DeRez.
  Options are compared in §8.9.

---

## 1. Reproduction and observation commands

Host tool build (already present in this checkout):

```sh
cd /home/wolfgang/Projects/Retro68
./build/build-host/Rez/Rez \
    -I build/toolchain/universal/RIncludes \
    -o /tmp/out.rsrc <input.r>
```

On Linux the default `ResourceFile` format is `basilisk`: `-o /tmp/out.rsrc`
writes an empty data fork at `/tmp/out.rsrc` and the actual resource fork at
`/tmp/.rsrc/out.rsrc`.

Issue #250 input (attachment URL from the GitHub issue HTML):

```sh
curl -sL -o /tmp/test.r \
  https://github.com/user-attachments/files/15524118/test.r.txt
timeout 10 ./build/build-host/Rez/Rez \
  -I build/toolchain/universal/RIncludes -o /tmp/out.rsrc /tmp/test.r
# -> exit 124 (timeout/hang)
( ulimit -v 1000000; timeout 20 ./build/build-host/Rez/Rez \
    -I build/toolchain/universal/RIncludes -o /tmp/out.rsrc /tmp/test.r )
# -> /tmp/test.r:1:1: error: unknown error   (std::bad_alloc caught by catch(...))
```

The `bad_alloc` confirms that the hang is a giant allocation, not an infinite
parser loop.

Existing tests:

```sh
ctest --test-dir build/build-host -R Rez --output-on-failure
```

Only `Rez/Test/UnitTests.cc` exists and it tests the lexer and `BinaryOutput`
only. There are no golden compile tests. `Rez/Test.r` is a stale hand test that
`#include`s a non-existent absolute path (`CExamples/Sample.r`); it is not wired
into CTest. The "test.r" in the issue is a different file (the decompiled
`FONT`).

---

## 2. The Rez language

Primary reference: `/home/wolfgang/Projects/LegacyDocs/Rez Documentation/DeRez and Rez`
(Apple DocViewer, 1994/1995). It is largely readable as MacRoman/ISO-8859 text
after `tr '\r' '\n' | strings`; the interesting sections are:

- "Structure of a resource description file"
- "Resource description statements" (include/read/data/type/delete/change/resource)
- "Data-type specifications", "Fill and align types", "Array type", "Switch type"
- "Symbol definitions"
- "Labels", "Built-in functions to access resource data", "Declaring labels within arrays", "Label limitations"
- "Preprocessor directives"
- "Resource description syntax" (numbers, expressions, variables/functions, strings, escapes)
- "Rez--resource compiler", "DeRez--Resource decompiler"

### 2.1 The execution model: a bit stream, not bytes

- The resource is treated as a **stream of bits**. Integers and strings may
  start at any bit position. `fill bit`, `bitstring[n]`, `align nibble/byte/word/long`
  make this explicit.
- `BinaryOutput::write(nBits, value)` writes MSB-first; `peek(bitPos, size)`
  reads arbitrary bit ranges. Bit positions in labels are **relative to the
  start of the resource** and measured in bits.
- Numeric arithmetic is 32-bit signed. Values are truncated to the field width
  when written. `unsigned` only affects DeRez display; it is ignored by Rez
  (per the manual, p. 15).
- Literals (`'ABCD'`) are numbers; strings (`"ABCD"`) are byte strings.
  Short literals are zero-extended on the high side (`'A' == 65`,
  `'AB' == 0x4142`).

### 2.2 Top-level statements

| Statement | Meaning | Current status |
|---|---|---|
| `type ...` | Declare a schema for a type (or type+ID) | implemented |
| `resource ...` | Compile data using the latest matching schema | implemented |
| `data ...` | Raw string/hex data as a resource | implemented |
| `read ...` | Read a file's data fork as a resource | **not implemented** (token only) |
| `include ...` | Copy resources from another resource file | **not implemented** (token only) |
| `change ...` / `delete ...` | Alter an existing output file | **not implemented** (token only) |

The preprocessor (`#include`, `#define`, `#undef`, `#if/#elif/#else/#endif`,
`#printf`) runs before the Rez grammar (Boost.Wave).

### 2.3 Type schemas

A `type` is a sequence of field declarations. The key semantic distinction,
which is easy to get wrong:

```rez
type 'X' {
    byte a;              // needs a value from the resource body
    byte b = 2;          // constant: always 2, consumes NO value
    byte off = 0, on = 1;// symbolic names: still needs a value; 0/1 are just names
    byte c, d = 7;       // c needs a value; d is a symbolic name for 7
};
```

More precisely:

- `type-name [= expr]` / `[n] [= expr]`: **anonymous default/constant**. This
  is a field whose value is fixed by the schema. It consumes no input value.
  Compilation writes `expr`; DeRez omits it from the data body.
- `type-name IDENT [= value]`: a **symbolic value of the field**. The field
  still needs a value; writing `IDENT` in the data body means "write that
  number". Consecutive names without explicit values get 0, 1, 2, ...
  (starting at 0 for the first name of that field).
- Named values are visible only while evaluating that field's own value (and
  its enclosing field's value expressions). `lookupIdentifier()` checks the
  current `Field` first, then global labels.
- `key` marks the constant field used to select a `switch` case when
  decompiling. Current Rez parses it but ignores it.
- `hex`, `literal`, `binary`, `decimal`, `octal`, `unsigned` are display
  attributes for DeRez. Rez ignores them (except that they affect parsing of
  the declaration). Current parser supports `hex`, `key`, `unsigned`,
  `literal`, `binary`; not `decimal`/`octal`.

Data types:

| Type | Size / semantics |
|---|---|
| `boolean` | 1 bit, unsigned; `true`/`false` are predefined macros |
| `bitstring[n]` | n bits (n <= 32; n is an expression) |
| `byte` | 8 bits |
| `integer` / `int` | 16 bits |
| `longint` | 32 bits |
| `char` | 8 bits; value is a 1-char string or a symbolic string |
| `string[n]` | n **bytes**, no length header; `char` == `string[1]` |
| `pstring[n]` | n **characters**; total n+1 bytes; length byte clamped to 255 |
| `wstring[n]` | n characters; total n+2 bytes; length word clamped to 65535 |
| `cstring[n]` | n bytes total, n-1 characters + terminating NUL; **not implemented** |
| `hex string[n]` | n bytes; DeRez prints as `$"..."` |
| `point` | 2 x 16-bit: `{v, h}` |
| `rect` | 4 x 16-bit: `{top, left, bottom, right}` |

String length behavior (manual p. 16): with a length indicator, data is
truncated or right-padded with NULs. Without one, `pstring`/`wstring`/`cstring`
derive the length from the supplied content; a plain `string` without `[n]`
takes the supplied content's length. In DeRez, a plain `string`/`hex string`
without a length consumes the rest of the enclosing structure.

`fill` and `align`:

- `fill bit|nibble|byte|word|long [n]` writes zero bits; the size is
  `unit * n`. `fill long` == `fill word[2]` == `fill bit[32]`.
- `align bit|nibble|byte|word|long` pads with zero bits until the current
  position is aligned. Align depends on the current bit position.

### 2.4 Arrays

Forms:

```rez
array Name { ... };          // named, used by $$CountOf
array [expr] { ... };        // fixed element count
array { ... };               // anonymous/open-ended
wide array ...               // wide is a DeRez formatting hint
```

Semantics:

- The element list is repeated **zero or more times**. In Rez, the number of
  elements is determined by the data supplied in the resource body.
  `[expr]` is a consistency constraint ("must be exactly expr elements").
- An array named `A` is intended to be referenced by a `$$CountOf(A)` in an
  earlier field. In Rez, `$$CountOf(A)` is the number of elements supplied.
  In DeRez, the manual says a preceding `$$CountOf(A)` lets DeRez know the
  count (i.e. the count is recovered from the decoded value of that field).
- `wide` only changes DeRez's line breaking.
- **Element separators are semantically significant.** In a *resource body*,
  commas separate elements and semicolons terminate elements. They are both
  accepted as delimiters, and mixed forms work (`{1,2;3,4}` = 4 elements), but
  they differ in how empty/all-constant elements are counted:
  ```rez
  {}      // 0 elements
  {,}     // 2 empty elements (comma separates two positions)
  {, ,}   // 3 empty elements
  {;}     // 1 empty element (semicolon terminates one element)
  {;;}    // 2 empty elements
  {;;;}   // 3 empty elements
  ```
  For elements that contain value-consuming fields, an empty element is an
  error: Apple Rez rejects `{,}` and `{;}` for `array { integer; }`. Trailing
  delimiters are accepted and do not create an extra element (`{1,2,}`,
  `{1,2;}`, `{1;2;}` all contain 2 elements).
  The only ambiguous case that needs a semicolon is a **single all-constant
  element** (`{;}`); `{,}` would mean two elements and `{}` zero.
  This distinction is in the *data*, not in the `type`: a type declaration only
  uses `;` to terminate field declarations. DeRez does not mirror the input's
  separator style; it canonicalises to commas between elements and emits a
  lone `;` for a single all-constant element (observed on Apple DeRez, §9.4).
  The manual's `xyzy` example relies on this:
  ```rez
  type 'xyzy' { array Increment { integer = $$ArrayIndex(Increment); }; };
  resource 'xyzy' (0) { { } };    // 0 elements
  resource 'xyzy' (1) { { , } };  // 2 elements
  resource 'xyzy' (3) { { ;; } }; // 2 elements
  resource 'xyzy' (4) { { ; } };  // 1 element
  ```
  The current parser flattens commas and semicolons into a single item list,
  so this distinction and the empty-element cases are lost (see §4.6).
- Nested arrays add subscripts. Labels inside arrays are indexed 1..n, with
  one subscript per nesting level, rightmost varying fastest
  (`foo[1,2]`, `foo[2,1]`, ...).
- `$$ArrayIndex(A)` returns the current 1-based index of array `A`.
- `$$CountOf(A[sub...])` exists in the corpus (e.g.
  `Quickdraw.r:393`) but the current implementation asserts that it has no
  arguments.

### 2.5 Switch

```rez
switch {
  case Button:
      boolean enabled, disabled;
      key bitstring[7] = 4;
      pstring;
  case CheckBox:
      ...
};
```

- In the resource body, the case is selected by the tag:
  `Button { enabled, "OK" }`.
- The `key` field is a constant inside the case. DeRez reads the data at the
  key field's position and matches it against the cases to select one.
- Cases may nest (e.g. DITL `HelpItem { disabled, HMScanhdlg {-6042} }`).
- Current compiler selects by tag and ignores the key entirely.

### 2.6 Labels and built-in functions

A label is `name:` placed between fields; its value is the **bit offset from
the start of the resource** of the position where it occurs.

- Labels are local to a type declaration.
- More than one label may be placed at the same position.
- Labels may be referenced from expressions, including forward references.
- In arrays, labels are indexed by the array subscripts.
- For the peek functions (`$$Byte/$$Word/$$Long/$$BitField`) the manual
  requires the label to occur **lexically before** the expression.

Built-ins:

| Function | Meaning | Current status |
|---|---|---|
| `$$CountOf(A)` | number of elements of array A | implemented (no subscripts) |
| `$$ArrayIndex(A)` | current 1-based index in array A | implemented |
| `$$Word(label)` | 16 bits at label | implemented |
| `$$Byte(label)` | 8 bits at label | implemented |
| `$$Long(label)` | 32 bits at label | implemented |
| `$$BitField(label, start, n)` | n bits at label+start | implemented |
| `$$Read("file")` | file content as a string | implemented |
| `$$Resource(file, 'type', id)` | resource contents as a string | not implemented |
| `$$ResourceSize` | bytes compiled so far (Rez) / total size (DeRez) | not implemented |
| `$$PackedSize(start, rowBytes, rowCount)` | PackBits unpacked size | not implemented |
| `$$Date`, `$$Time`, `$$Day`, `$$Hour`, ... | environment values | not implemented |
| `$$Format(...)` | printf-like string | not implemented |
| `$$Shell(...)` | MPW shell variable | not implemented |
| `$$Type`, `$$ID`, `$$Name`, `$$Attributes` | current resource metadata | not implemented |

Apple restriction discovered on the emulator (§9.4.10): a `$$CountOf(A)`
reference requires array `A` to be declared **lexically before** the reference.
Both Apple Rez and DeRez report `Can't find the array 'A'` otherwise. Our
implementation already accepts forward `$$CountOf` in Rez, and the new design
makes it natural (the count is structural). This is one of the intended
supersets.

"Environment variables" in the manual means the predefined Rez variables and
functions, not shell environment variables. They are listed in the
"Variables and functions" section (p. 41 of the DocViewer document; around the
"Variables and functions" heading in the extracted text):

- string-valued: `$$Date`, `$$Time`, `$$Name`, `$$Version`, `$$Format(...)`,
  `$$Resource(...)`, `$$Shell(...)`;
- numeric-valued: `$$Day`, `$$Hour`, `$$Minute`, `$$Month`, `$$Second`,
  `$$Weekday`, `$$Year`, `$$Attributes`, `$$ID`, `$$Type`;
- `$$Shell("name")` is the only true shell-environment accessor (the current
  value of an MPW Shell variable); the date/time ones are clock values.
- `$$ResourceSize` is direction-dependent: while Rez'ing it is the number of
  bytes compiled so far; while DeRez'ing it is the total resource size. The
  `KSWP` schema in `Script.r` documents this explicitly and uses the
  preprocessor's `DeRez` value (0 while Rez'ing, 1 while DeRez'ing) to adjust
  an array count (`array [$$ResourceSize / 4 - DeRez]`). This is direct corpus
  evidence that array-size expressions are evaluated *after* the array's
  elements in Rez, and that `DeRez` is a meaningful preprocessor symbol.

Operators implemented by the parser: `( )`, unary `-`, unary `~`, `*`, `/`,
`+`, `-`, `<<`, `>>`, `&`, `^`, `|`, `==`, `!=`. Missing vs. the manual: `%`,
`>`, `>=`, `<`, `<=`, unary `!`, `&&`, `||`. Precedence in the current grammar
matches the manual (notably `+` binds tighter than `<<`).

Strings: adjacent string literals concatenate; `$"..."` is a hex string
(spaces ignored, nibbles); `$$read` can be used where a string is expected.
Escape handling is partial (see §7).

### 2.7 The inverse relationship (Rez vs. DeRez)

The same schema is used in two directions:

| Quantity | Rez | DeRez |
|---|---|---|
| Field that needs a value | value comes from the resource body | value is read from the blob |
| Constant/default `= expr` | computed and written | skipped; may be verified |
| `key` field | selected by the data tag; value written | used to select the case |
| `$$CountOf(A)` | structurally known (number of supplied elements) | recovered from the decoded field value / constraints |
| `$$ArrayIndex(A)` | structurally known | known from the loop |
| Label | computed bit offset | recorded bit offset while reading |
| `$$Word(label)` | read back already/now-known data at label | read directly from the blob |
| `$$ResourceSize` | current write position | total blob size |
| `hex string [expr]` | expr may force/pad the supplied content | expr determines how many bytes to read |
| Open-ended array | element boundaries come from the input tree | ambiguous; needs heuristics/backtracking |

The manual states DeRez cannot decompile schemas with more than one undefined
(forward) label in an expression and falls back to `data` statements; Rez can
compile such schemas. `Collections.r`'s `flac` header comment documents this
explicitly.

### 2.8 Resource specs and attributes

```rez
resource 'TYPE' (id [, "name"] [, attribute ...]) { ... };
data     'TYPE' (id [, "name"] [, attribute ...]) { ... };
```

- `TYPE` is a 4-character literal (`'STR '`, `'APPL'`, ...), stored as a
  32-bit value (`ResType`). It is case-sensitive.
- `id` is a signed 16-bit resource ID. `65535` and `-1` denote the same
  resource; the current `ResRef` stores `short`, so be careful when printing.
- The name is a Pascal string represented by the Resource Manager; it should
  not exceed 255 characters.
- Attribute keywords map to the classic bits:
  `sysheap`/`appheap` = 0x40, `purgeable`/`nonpurgeable` = 0x20,
  `locked`/`unlocked` = 0x10, `protected`/`unprotected` = 0x08,
  `preload`/`nonpreload` = 0x04, `changed`/`unchanged` = 0x02.
  Defaults are `appheap`, `nonpurgeable`, `unlocked`, `unprotected`,
  `nonpreload`, `unchanged`. Bit 0x01 (compressed) and 0x80 are reserved;
  Rez must not set them. Rez should refuse to override a `protected` resource
  unless `-ov` is given (not implemented today).
- The current parser also accepts them in any order and evaluates the ID and
  name with a null context at parse time (see §4.1).
- `Rez` overwrites an existing resource of the same type/ID without warning.
  `-a` appends; `change`/`delete` are the only ways to rename/remove existing
  resources and are not implemented yet.
- **Top-level separators:** Apple Rez accepts only commas between top-level
  resource items (a trailing `;` is tolerated, but `128; x;` is a syntax
  error). Our current parser accepts semicolons as top-level separators, and
  our own `LaunchAPPLServer.r` relies on that. Keep this permissiveness as an
  intentional superset, but our sample files have been normalised to Apple
  syntax so they can be used as differential-test inputs (`0d1a863613`;
  §10.1.7).

### 2.9 Deferred statements and functions (summaries for the scope decision)

These are documented by Apple but not implemented today. None is needed for the
initial shared-core/Rez rewrite; they are listed here so we can decide later.

- **`include`** (resource-file include, distinct from `#include`):
  `include "file" [type [(name | id[:id])]];` copies resources from another
  **resource file** into the output. Variants include `include "file" not type;`
  (all resources except a type), `include "file" type1 as type2;` (rename the
  type), and `include "file" type1 (name/id[:id]) as type2 id [,name]
  [,attrs];`. The special variables `$$Type`, `$$ID`, `$$Name`, `$$Attributes`
  are available in the `as` clause. This is a compile-time resource copy, not a
  text include.
- **`read`**: `read 'TYPE' (id [,name] [,attrs]) "file";` reads a file's
  **data fork** and stores it as a resource of the given type/ID. (The current
  CLI's `--data` copies a data fork into the output file, and `--copy` copies
  resources, but the `read` statement itself is not parsed.)
- **`change`**: `change type1 [name | id[:id]] to type2 id [,name] [,attrs];`
  changes the type/ID/name/attributes of resources already in the output file.
  Only meaningful with append (`-a`). `$$Type/$$ID/$$Name/$$Attributes` are
  available. Not implemented.
- **`delete`**: `delete type [name | id[:id]];` removes resources from the
  output file; only meaningful with append. Not implemented.
- **`$$PackedSize(start, rowBytes, rowCount)`**: calls the ToolBox
  `UnpackBits` algorithm `rowCount` times on the data at `start` and returns
  the unpacked size in bytes. The manual says to use it only when decompiling;
  it is needed for `Pict.r`/`PictUtils.r`. It requires a PackBits decoder over
  the input bits, so it is naturally a DeRez feature.
- **`$$Resource("file", 'type', id | "name")`**: reads one resource from
  another resource file and returns its data as a string. Used by the
  `MixedMode.r` `fdes`/`sdes` comments to embed 68K code. Straightforward to
  implement on top of `ResourceFile`; not needed for our corpus.
- **`$$Format("format", args...)`**: printf-like formatting into a string
  (the string-returning counterpart of the `#printf` preprocessor directive;
  at most 20 arguments). Useful for generating version strings; not needed for
  our corpus.
- **Date/time variables** (`$$Date`, `$$Time`, `$$Day`, ...): clock values.
  `$$Shell("name")` is the only actual shell-environment accessor. Low
  priority; easy to add as constant/native expressions later.

None of these affects the symbolic layout core, so they can be added
afterwards without architectural changes (except `$$PackedSize`, which needs
the DeRez bit reader/PackBits decoder).

---

## 3. Corpus: what real type definitions use

### 3.1 Universal Interfaces 3.4 (81 `.r` files)

`build/toolchain/universal/RIncludes/*.r`.

Construct counts (rough):

- `$$ArrayIndex`: 287 uses; `$$CountOf`: ~140 (mixed capitalization);
  `$$Word`: 76; `$$BitField`: 59; `$$PackedSize`: 8; `$$ResourceSize`: 6;
  `$$Long`: 6; `$$Read`: 7; `$$Resource`: 3; `$$Format`: 1.
- `hex`: 326 field declarations; `literal`: 154; `binary`: 4.
- 2 ID-specific type declarations (`INTL (0)`, `INTL (1)`).
- `cstring` appears in `Cmdo.r`, `Components.r`, `QTStreamingComponents.r`.
- `switch`/`key` appear in 15 files.
- `#if derez` is used to provide separate Rez/DeRez schemas (e.g. `Icons.r`
  `icns`, `PictUtils.r`).

Current parser status when compiling each file as type-only input: **68 of 81
parse**. Failures:

| File(s) | Cause |
|---|---|
| `Components.r`, `Cmdo.r`, `QTStreamingComponents.r`, via `ApplicationServices.r`, `Carbon.r`, `CoreServices.r`, `ImageCodec.r`, `QuickTime.r` | `cstring` not supported |
| `CommResources.r` | `case Read:` — keyword used as an identifier |
| `OSUtils.r` | `boolean or, and;` — keywords used as identifiers |
| `PictUtils.r`, `Pict.r` | `$$PackedSize` not tokenized/implemented |
| `SIOW.r` | includes a non-existent `SIOW.h` (not a Rez issue; also the failure path core-dumps) |

Representative hard schemas:

- **`Fonts.r` `FONT`** (the issue #250 schema): peeks into labels, dynamic
  bitmap length, dynamic location/width table lengths, optional conditional
  arrays based on `FontType` bits.
- **`Fonts.r` `FOND`**: mixed forward labels (`WidthTable[1] >> 3`), labels
  inside nested arrays, conditional arrays, `$$Long(CharCodeOffset[1])`, and
  the same label name used for an outer array and inner table.
- **`Icons.r`**: `$$Word(maskRowBytes) * PIXMAPHEIGHT`,
  `$$BitField(pMapRowBytes, 0, 13) * PIXMAPHEIGHT`,
  `hex string[$$Long(len[$$ArrayIndex(elementArray)]) - 8]`,
  `icns` with `#if derez` variants.
- **`CodeFragments.r` `cfrg`**: computed field before a `pstring` using
  `memberEnd[$$ArrayIndex(memberArray)] - memberStart[...]`, nested switch
  cases, `key integer`, `align long`.
- **`Quickdraw.r`**: `$$Countof(ColorSpec[$$ArrayIndex(PixPatArray)])`.
- **`IntlResources.r`**: long chains of forward label differences for table
  lengths (`hex string [(fetchHook1 - initHook1) >> 3]`), switches on data.
- **`PictUtils.r`**: PICT opcode decoding; `$$PackedSize`; array-indexed
  labels; comparisons `<`/`>=` (not currently parsed!).
- **`Collections.r` `flac`**: documented as Rez-able but not DeRez-able due to
  multiple forward labels.

### 3.2 Self-referential ("ppat-style") length expressions

The old `ppat` template is explicitly optional:
`Quickdraw.r:250-260` sets `ppat_RezTemplateVersion` to 0 only when `oldTemp`
is defined; the default is 1 and does not use the cycle.

The old template contains:

```rez
    PixelData:
        hex string [(ColorTable - PixelData) / 8];
    ColorTable:
```

Here `PixelData` is the label at the start of the string and `ColorTable` is a
later label, so the declared length is exactly the string's own length: the
equation `L = L` has no unique solution.

This pattern is **not unique**. It occurs in the legacy international
resources and old cursor template. Found instances (all labels are the string
start and the next label):

| Location | Context |
|---|---|
| `Quickdraw.r:175` | `crsr` template with `crsr_RezTemplateVersion == 0` |
| `Quickdraw.r:302` | old `ppat` template (`oldTemp` / version 0) |
| `IntlResources.r:251,253,255,257,259` | `itl2` case `pre604` (five consecutive hook-code strings) |
| `IntlResources.r:284` | `itl2` extra header |
| `IntlResources.r:295,297,299,301,303,305,307,309,311,313,315` | `itl2` hook code and tables (11 strings) |
| `IntlResources.r:338,340,342,347` | `itl2` word tables |
| `IntlResources.r:370,372,374` | `itl2` wrap tables |
| `IntlResources.r:387` | `itl2` find-script table |
| `IntlResources.r:451,453` | `itl4` code/table strings |

So roughly 30 occurrences, all in legacy/old-format schemas. The `itl2` and
`itl4` types use them throughout, not only behind a define.

Observed Apple behavior (emulator, §9.4):

- **Rez compiles** the synthetic cycle `Start: hex string [(End-Start)>>3];
  End: hex string;` with a 4-byte literal and writes exactly those 4 bytes.
  The supplied content length is therefore the base; the self-referential
  expression must be ignored/deferred when it cannot be resolved.
- **DeRez fails** with `Undefined variable (End) not allowed in expression.`
  and emits a `data` statement. So DeRez parity does *not* require solving
  self-referential lengths; the `data` fallback is acceptable (and matches the
  manual's statement that DeRez cannot decompile expressions with undefined
  forward labels).

Conclusion: support self-referential lengths in **Rez** via a content-length
fallback (otherwise `itl1`/`itl2`/`itl4` and the old templates are unusable);
for **DeRez**, falling back to `data` is fine and matches Apple.

### 3.3 Samples and LaunchAPPL server

| File | Types used | Features exercised |
|---|---|---|
| `Samples/Dialog/dialog.r` | `DLOG`, `DITL`, `SIZE` | named values, `rect`, `switch` + nested switch, `$$CountOf`, `wide array`, `fill`, `pstring`, `align`, constants |
| `Samples/SharedLibrary/library.r` | `cfrg` | one-element array, `align long`, `literal longint`, `pstring`, `$$CountOf`, computed field from array-indexed forward labels, `key integer` |
| `Samples/SystemExtension/SystemExtension.r` | custom `INIT` from `libretro/Retro68.r` | `hex string` named values, `$$read`, macro-expanded field declarations |
| `Samples/WDEF/wdef.r` | none (`data`) | `$$read`, raw `data` |
| `Samples/WDEF/wdefppc.r` | `WDEF` as `rdes` (`MixedMode.r`) | `type ... as ...`, macros, `fill bit`, `align`, forward label arithmetic, trailing `hex string`, `$$Read` |
| `Samples/WDEF/wdefshell.r` | `MENU`, `MBAR`, `STR#`, `WIND`, `SIZE`, `data` | open-ended MENU item array, pstrings, `data` |
| `LaunchAPPL/Server/LaunchAPPLServer.r` | `MENU`x4, `MBAR`, `WIND`x2, `STR#`x2, `SIZE`, `FREF`, `BNDL`, `DLOG`, `DITL`, `data` | the broadest real-world sample: nested DITL switch (`HelpItem { ..., HMScanhdlg {-6042} }`), BNDL nested arrays with `$$CountOf(...)-1`, FREF literal, `type 'R68L' as 'STR '` |
| `LaunchAPPL/Server/LauncherIcon.r` | `icl8`, `icl4`, `ICN#`, `ics8`, `ics#`, `ics4`, `data ppat` | fixed-size `hex string[n]`, array of 2 icons, raw data |
| `libretro/Retro68APPL.r`, `RetroPPCAPPL.r`, `RetroCarbonAPPL.r` | `CODE`, `SIZE`, `cfrg`, `carb` | `cfrg` array; empty resource (`type 'carb' {}` + `resource 'carb' (0) {}`) |

The samples are intentionally simple; the universal interfaces are where the
hard cases live.

---

## 4. Current architecture (code map)

### 4.1 Front end

- `RezLexer.cc` / `RezLexerNextToken.cc`
  - Boost.Wave preprocesses (`#include`, macros), then tokens are translated
    to Rez tokens. Keywords are matched case-insensitively by lowercasing.
  - Predefined macros: `DeRez=0`, `Rez=1`, `true=1`, `false=0`, `TRUE=1`,
    `FALSE=0`. Note: Wave macros are case-sensitive, but Rez macros are not.
    `Icons.r` uses `#if derez`; it currently works for Rez only accidentally
    (lowercase `derez` is undefined -> 0).
  - `preFilter()` strips trailing junk after `#endif` and converts `\$XX`
    escapes to `\0xXX`.
  - Number handling: decimal, `0x`, `0b`, leading-zero octal, `$ABCD` (hex).
  - String escapes: `\n`, `\r`, `\t`, octal (`\ooo`, only if first digit
    0-3), `\0xXX`, `\$XX`. Missing `\b`, `\f`, `\v`, `\?`, `\'`, `\"`,
    decimal `\0Dddd`, binary `\0Bbbbbbbbb`.
  - Keyword/identifier collision: `or`, `and`, `read`, etc. always become
    tokens, so they cannot be used as symbol/case names. This breaks
    `OSUtils.r` and `CommResources.r`.
  - Known bug: `KEYWORD(PSTRING, "wstring")`.
  - There is no `CSTRING` token.
- `RezParser.yy`
  - Builds `TypeDefinition` (`FieldList`) and `CompoundExpr` resource bodies.
  - `type ... as ...` copies the `shared_ptr` of the target schema.
  - `resource` bodies are flat `CompoundExpr`s; commas and semicolons are
    equivalent; trailing separators allowed.
  - Resource ID, name, and attributes are evaluated **at parse time** with a
    null compiler context (`evaluateInt(nullptr)` / `evaluateString(nullptr)`),
    so IDs/names cannot depend on compile state (and a label/identifier in an
    ID would dereference null in `IdentifierExpr::lookup`).
  - Attribute parsing supports identifier keywords and string names, not
    numeric attribute expressions.
  - `data` supports only string expressions (including `$"..."`, concatenation,
    `$$read`), which is sufficient for raw data.
- `RezWorld.cc`
  - Holds `map<TypeSpec, TypeDefinitionPtr>`; `getTypeDefinition` prefers an
    ID-specific schema, then an unqualified one.
  - `addResource` immediately constructs a `ResourceCompiler` and compiles.
  - `addData` adds a `Resource` directly.

### 4.2 Type schema AST (`ResourceDefinitions.h`)

```
Field
├── SimpleField        (boolean/byte/integer/longint/rect/point/char/
│                       pstring/wstring/string/bitstring; attrs; arrayCount;
│                       value; namedValues)
├── FillAlignField     (bit/nibble/byte/word/long; count; isAlign)
├── LabelField         (name)
├── FieldList          (vector<FieldPtr>)
│   └── ArrayField     (name; count)
├── SwitchField        (map<tag, FieldListPtr>)
└── TypeDefinition : FieldList
```

Notable:

- `SimpleField::needsValue()` is `!value`; only an anonymous `= expr` sets
  `value`. Named `name = expr` entries go into `namedValues`.
- `addNamedValue(name)` implements implicit consecutive values via a
  `BinaryExpr(PLUS, previous, 1)`.
- `attrs` is parsed but `hex`/`literal`/`binary`/`unsigned` are ignored by the
  compiler; `key` is ignored entirely.
- `wide` is parsed (`array_attributes: %empty | "wide"`) and then thrown away.

### 4.3 Expressions (`Expression.h` / `Expression.cc`)

`IntExpr`, `StringExpr`, `CompoundExpr`, `CaseExpr`, `BinaryExpr`,
`UnaryExpr`, `IdentifierExpr` (with subscripts), `CountOfExpr`,
`ArrayIndexExpr`, `ReadExpr`, `PeekExpr`, `UnimplementedExpr`.

- `evaluateInt/evaluateString` take a `ResourceCompiler*`.
- `IdentifierExpr::evaluateInt` **returns 0 unconditionally in the pre-pass**,
  even for labels/values that are already defined. This is the direct cause of
  the FONT explosion.
- `IdentifierExpr::lookup` builds `Subscripts` by evaluating arguments; then
  `ResourceCompiler::lookupIdentifier` checks the current field's named values
  first, then the global label map.
- `CountOfExpr` calls `ctx->getArrayCount(name)`; it asserts no subscripts.
- `ArrayIndexExpr` calls `ctx->getArrayIndex(name)`.
- `PeekExpr` evaluates its address expression (a label), adds offset, and calls
  `ctx->peek(bitPos, size)`.
- `ReadExpr` reads a file relative to the process CWD (not the include path).

### 4.4 The compiler (`ResourceCompiler.h/.cc`)

State:

```
BinaryOutput: currentOffset, data, prePassData, prePass
ResourceCompiler:
    world, typeDefinition, body
    labelValues: map<(name, Subscripts), ExprPtr>   // labels -> IntExpr(offset)
    arrayCounts: map<(name, Subscripts), int>
    curArrayIndices: map<name, int>                 // not a stack
    currentField, currentSubscripts
```

`compile()`:

```cpp
reset(true);  typeDefinition->compile(body, this, true);
reset(false); typeDefinition->compile(body, this, false);
```

- `reset(false)` moves pass-1 `data` into `prePassData` and clears `data`.
- `problem()` is suppressed in pass 1.
- Labels defined in pass 2 overwrite pass-1 values **as the pass proceeds**;
  therefore forward references in pass 2 still see pass-1 offsets.
- There is no third pass, no convergence check, and no consistency check
  between `prePassData` and `data`.

Writing/reading:

- `write(nBits, value)` writes bits MSB-first. `mask = 1 << (nBits-1)` is
  undefined behavior for `nBits == 0`.
- `peek(bitPos, size)` combines current `data` with `prePassData` and zeros
  beyond both.

Field compilation (`ResourceDefinitions.cc`):

- `FieldList::compile`: walks fields; each field that `needsValue()` consumes
  the next item from the flat `CompoundExpr`; otherwise calls
  `compile(nullptr)`. Reports "not enough values"/"extra value" in pass 2.
- `SimpleField::compileInt`: width from the type (bitstring uses
  `arrayCount->evaluateInt()`), value from `value ? value : expr`, write.
- `SimpleField::compileString`:
  - evaluate content;
  - if `arrayCount` or `char`, evaluate `requestedSize` (bytes/characters);
    truncate or **pad the string to that size**;
  - for pstring/wstring, write the length header (clamped).
  - The FONT bug happens in the `str.insert(...)` padding.
- `SimpleField::compileCompound`: point/rect, 2 or 4 x 16-bit.
- `ArrayField::compile`: iterate over the flat item list until it is
  exhausted; each iteration consumes exactly the fields of one element that
  need a value. The declared `[expr]` count is only checked with
  `assert(expected == iterations)` in pass 2. If no field in the element needs
  a value, the loop never advances `i` -> **infinite loop for a non-empty
  body** (another hang class).
- `SwitchField::compile`: `cases[caseExpr->tag]` (operator[] can insert null);
  `assert(caseDefinition)`; ignores `key`.
- `LabelField::compile`: `defineLabel(name)` stores `IntExpr(currentOffset)`.
- `FillAlignField::compile`: writes zeros; align computes padding from
  `compiler->tell()`.

Array bookkeeping:

- `beginArrayScope`: for named arrays, records
  `arrayCounts[(name, currentSubscripts)] = max(previous, index)` and then
  **also** `arrayCounts[(name, empty)] = count`, overwriting the global entry
  with the current instance's count. Then pushes the index onto
  `currentSubscripts`.
- `getArrayCount`: searches from the current subscript path outward, returning
  the first match, else 0.
- `curArrayIndices` is a simple map, so recursive/nested arrays with the same
  name would clobber each other.

### 4.5 What the two-pass design assumes

It works when:

1. Every size/length used for layout can be computed in pass 1 using only
   constants and backwards labels/peeks, or the pass-1 value is "close enough"
   that pass 2's forward label references remain correct.
2. Reading back data in pass 2 for `$$Word`/`$$Long`/`$$BitField` sees either
   current-pass data or correct pass-1 data at the same offsets.
3. `$$CountOf` values are structural and thus identical in both passes
   (true in the current parser) or pass-1 side tables are sufficient.
4. No data-dependent size differs between passes in a way that affects a
   forward label used earlier.

Issue #250 violates (1) catastrophically; many `FOND`/`icns`/`cfrg` schemas are
fine only because their dynamic sizes are derived from **forward labels used
in computed fields**, which don't influence layout, or from values whose
pass-1 evaluation happens to be irrelevant.

### 4.6 Lost information (important for DeRez and for full Rez compatibility)

- Comma vs semicolon is lost; element boundaries in arrays are inferred from
  "how many fields need values". This cannot represent all-constant elements
  (`{;}`) or variable-arity elements robustly.
- `wide` is lost.
- `key` is parsed but not attached to the field in a usable way.
- No source location on all AST nodes (only fields and expressions).
- No distinction between "unknown yet" and "known 0" in evaluation.
- No mode flag for Rez vs DeRez in lexer/preprocessor or parser.

---

## 5. Issue #250 in detail

### 5.1 The schema

`build/toolchain/universal/RIncludes/Fonts.r:200-263` (abridged; the optional
`Array [...]` blocks contain the actual element arrays):

```rez
type 'FONT' {
    FontType:
        boolean = 1;
        boolean doExpandFont, dontExpandFont;
        boolean proportionalFont, fixedWidthFont;
        boolean = 1;
        unsigned bitstring[2] = 0;
        boolean blackFont, colorFont;
        boolean notSynthetic, isSynthetic;
        boolean nofctbRsrc, hasfctbRsrc;
        unsigned bitstring[3] = 0;
        unsigned bitstring[2] oneBit, twoBit, fourBit, eightBit;
        boolean noCharWidthTable, hasCharWidthTable;
        boolean noImageHeightTable, hasImageHeightTable;
    FirstChar:      integer;
    LastChar:       integer;
                    integer;        // width max
                    integer;        // kern max
                    integer;        // neg descent
                    integer;        // font rect width
    Height:         integer;
    Offset:         unsigned integer = ((WidthTable - Offset) / 16);
                    integer;        // ascent
                    integer;        // descent
                    integer;        // leading
    RowWords:       integer;
    hex string [($$Word(RowWords) << ($$BitField(FontType, 12, 2) & 3) + 1)
                * $$Word(Height)];
    array [$$Word(LastChar) - $$Word(FirstChar) + 3] { integer; };  // location
    WidthTable:
    array [$$Word(LastChar) - $$Word(FirstChar) + 3] { integer; };  // offset/width
    Array [($$Word(FontType) & 0x0002) != 0] { array [...] { integer; }; };
    Array [($$Word(FontType) & 0x0001) != 0] { array [...] { integer; }; };
};
```

Note that `$$Word`/`$$BitField` are **bit-level reads**, and the length
expression's result is in **bytes** (for strings).

### 5.2 The input file

`test.r` (221 lines, attached to the issue) has one `FONT` resource:

- Flags select `doExpandFont`, `proportionalFont`, `blackFont`,
  `notSynthetic`, `nofctbRsrc`, `oneBit`, `noCharWidthTable`,
  `noImageHeightTable`. Each of these is the **first** symbol in its boolean
  declaration, so it maps to 0. The only 1-bits are the two reserved
  `boolean = 1` fields at bit 0 and bit 3. Flags word = `0x9000` (confirmed by
  Apple Rez's actual output on the emulator; see §9.4).
- The 11 integer inputs are:
  `0, 40, 16, 0, 0, 16, 16, 16, 0, 0, 9`.
  With `Offset` computed (not supplied), this maps to:
  `FirstChar=0, LastChar=40, widthMax=16, kernMax=0, negDescent=0,
  rectWidth=16, Height=16, ascent=16, descent=0, leading=0, RowWords=9`.
- The hex string is 18 lines x 16 bytes = **288 bytes**.
- `LastChar - FirstChar + 3 = 43`; both provided arrays have 43 elements.
- The two optional arrays are empty (`{ }`), consistent with flag bits
  14/15 = 0.
- Header size: 16 bits flags + 12 integer-sized fields (`Offset` included) =
  208 bits. Bitmap 288 bytes. Location table 43*16 bits. WidthTable starts at
  3200 bits = 400 bytes; `Offset` field is at bit 128; the computed offset
  `(3200 - 128)/16 = 192`.

Correct values:

```
RowWords = 9, Height = 16
bitmap bytes = (9 << (depthBits + 1)) * 16 = (9 << 1) * 16 = 288
depthBits = $$BitField(FontType, 12, 2) = 0
```

### 5.3 What pass 1 actually computes

All `IdentifierExpr`s return 0 in the pre-pass, including label *addresses*
used by peek functions:

```
FontType  -> 0
RowWords  -> 0
Height    -> 0
```

Therefore:

```
$$Word(RowWords)              -> peek(0, 16) = FontType = 0x9000
$$Word(Height)                -> peek(0, 16) = 0x9000
$$BitField(FontType, 12, 2)   -> peek(12, 2) = 0
```

Length expression:

```
(0x9000 << (0 + 1)) * 0x9000
= 0x12000 * 0x9000
= 73728 * 36864
= 2,717,908,992 bytes
```

`SimpleField::compileString` sees a 288-byte literal and a requested size of
~2.72 GB, so it calls `str.insert(str.end(), 2,717,908,704, '\0')`.

- Under `ulimit -v 1000000`, this throws `std::bad_alloc`, caught by the
  top-level `catch(...)` in `Rez.cc`, printing `unknown error`.
- Without a limit, it allocates (or thrashes), then writes ~21.7 billion bits
  one at a time through `BinaryOutput::write`, so it appears hung.

The array-count expressions also mis-evaluate in pass 1
(`$$Word(LastChar) - $$Word(FirstChar) + 3` becomes `peek(0)-peek(0)+3 = 3`),
but `ArrayField::compile` ignores the count for iteration and uses the 43
supplied elements, so that part is harmless here.

### 5.4 Why a correct pass 2 would produce the right bytes

At the point of the hex string in pass 2:

- `RowWords` and `Height` were already redefined with pass-2 offsets and their
  input values (9 and 16) are in `data`.
- `$$Word` reads current-pass data at those offsets.
- `$$BitField(FontType, 12, 2)` reads the flags (0).
- The length resolves to 288. The content is already 288 bytes.
- The label `WidthTable` used by the computed `Offset` field is still the
  pass-1 value until pass 2 reaches it, but in this schema pass-1 and pass-2
  layouts before it would agree if pass 1 had not exploded.

So this particular bug is caused by the *pre-pass zeroing*, not by the schema
being impossible to compile. But the general class remains: any size that
needs more than two rounds to settle, or any cycle, is mishandled.

### 5.5 Related latent failures in the current code

- **Infinite loop**: an array whose element has no value-consuming fields, with
  a non-empty body (`ArrayField::compile` never advances `i`).
- **`assert` crashes**: out-of-range `$$CountOf`/declared array counts,
  unknown switch tags (`assert(caseDefinition)`), non-compound array data,
  zero-length `write()` (`mask = 1 << -1`).
- **Silent wrong output**: forward labels in pass 2 observing stale pass-1
  offsets; `arrayCounts` global entries overwritten by nested instances;
  `curArrayIndices` clobbering for same-named nested arrays.
- **No value-range checking** despite the manual specifying ranges.
- **No cycle detection** (e.g. `ppat`'s
  `hex string [(ColorTable - PixelData) / 8]`, whose length equation is a
  tautology).
- **Strings**: missing `cstring`; `pstring`/`wstring` padding and truncation
  semantics only partially implemented; no `unsigned` decoding.
- **Parser keyword collisions** (`or`, `and`, `read`, ...).
- **Resource IDs/names evaluated at parse time** with a null context.

### 5.6 The "EVIL" example: forward `$$CountOf` and label dependencies

The example (using single quotes for the resource type code, as Rez requires):

```rez
type 'EVIL' {
    hex string [$$CountOf(A)];
SomeLabel:
    array A { integer; };
    integer = SomeLabel;
};
resource 'EVIL' (1) { $"0102 0304 05", {10,20,30,40,50} };
```

What it means:

- `$$CountOf(A)` is **structural** in Rez: A has 5 supplied elements, so the
  hex string is 5 bytes. The forward lexical position of A does not matter.
- `SomeLabel` is 5 bytes after the resource start: bit offset 40.
- The trailing `integer = SomeLabel` must therefore write 40 (0x0028).

Current Rez (two passes) actually compiles this exact example correctly:

```
0000 0011  01 02 03 04 05  000A 0014 001E 0028 0032  0028
```

- Pass 1: `$$CountOf(A)` is 0 (A not yet visited) -> string length 0.
- Pass 2: A's pass-1 array count is 5 -> string length 5. `SomeLabel` is
  redefined in pass 2 before the trailing integer, so the trailing value is
  correct. The string's size changing between passes does not matter because
  no *forward* reference to `SomeLabel` occurs.

Now add a forward use of the label:

```rez
type 'EVI2' {
    hex string [$$CountOf(A)];
    integer = SomeLabel;     // forward reference, before the array
SomeLabel:
    array A { integer; };
    integer = SomeLabel;
};
```

Current Rez silently produces **inconsistent output**: the first integer is
`0x0010` (16, the pass-1 position of `SomeLabel` after a zero-length string),
while the trailing integer is `0x0038` (56, the correct pass-2 position):

```
0000 0013  01 02 03 04 05  0010  000A 0014 001E 0028 0032  0038
                                  ^^^^                        ^^^^
```

This is the two-pass failure in its purest form: the same label has two
different values within one resource. A third fixed-point pass would correct
it (the layout is stable: count=5, string=5 bytes, label=56), but a lazy
symbolic graph resolves it directly.

In the **DeRez** direction the example is even more interesting. The string has
no length header, and its length is `$$CountOf(A)`. Let N = CountOf(A):

- string: N bytes;
- array: N integers = 2N bytes;
- trailing integer: `SomeLabel` = 8N bits.

So the resource size is `3N + 2` and the trailing value is `8N`: either
observation fixes N from the blob. This is exactly the equation/label-
difference model in §7.7.1 and is a good test for exceeding Apple. If the
solver is not implemented yet, correct behavior is the `data` fallback.

Apple behavior (confirmed on the emulator):

- Apple Rez **rejects** the type with `Can't find the array 'A'.` — a
  `$$CountOf(A)` reference requires A to be lexically declared before it.
- Apple DeRez likewise reports `Can't find the array 'A'.` and emits a `data`
  statement, even though a generator type can produce the exact 17-byte
  resource. It does not attempt the equations.
- We intentionally exceed this: forward `$$CountOf` is natural in our model
  (structural in Rez; an equation in DeRez).

Note: the type code must be written `'EVIL'` (single quotes), not `"EVIL"`;
Rez type codes are 4-character literals.

Note: the type code must be written `'EVIL'` (single quotes), not `"EVIL"`;
Rez type codes are 4-character literals.

---

## 6. The shape of the problem

The important reframing: Rez is a **schema instantiation and constraint
problem over a bit stream**, not a conventional two-pass assembler.

Given a schema `S` and a direction:

- Rez: input is a **data tree** `D` (values from the `.r` file); output is a
  bit string `B`. Structure is fully determined by `D`. Unknowns are sizes,
  label offsets, and computed field values.
- DeRez: input is a bit string `B`; output is a data tree `D` (and text).
  Some structure is determined by `B` (switch keys, string lengths, array
  counts encoded in fields); unknowns are cuts/choices.

Both directions need:

1. **Symbolic integers/positions.** Never represent "unknown" as `0`.
2. **A tree of regions** with symbolic start/size, preserving element
   boundaries and separators.
3. **Lazy, memoized evaluation with dependency tracking and cycle detection.**
   Evaluate on demand; a cyclic dependency is a diagnostic (with a chain),
   not a silent 0.
4. **Content access at a position** (peek). For Rez, read from the symbolic
   tree/content; for DeRez, read from the input blob.
5. **Structural counts.** Rez `$$CountOf`/`$$ArrayIndex` are known from the
   data tree. DeRez recovers them from field values or by parsing.
6. **Deterministic diagnostics and hard bounds.** Reject negative/huge sizes
   with a source location; never allocate based on an unresolved/0 value.
7. **Round-trip validation** for DeRez, with a `data` fallback.
8. **Positions are derived; sizes are primary.** Each node has one symbolic
   size. Positions are prefix sums of sizes anchored at either end. The
   implicit begin/end-of-resource anchors are both known in DeRez, so an
   array extent (a label difference) can be constrained from either direction;
   `$$CountOf` and computed fields provide the equations. This is the bridge
   between Rez and DeRez and replaces the notion of "passes".

A fixed number of passes is fundamentally the wrong control structure. A
dependency graph makes the number of passes irrelevant: dependencies are
resolved when needed, and a monotone layout is computed exactly once.

---

## 7. Proposed architecture

The goal is a single shared front end and evaluation core, with two drivers:
`compile()` and `decompile()`.

### 7.1 Layers

```
┌──────────────────────────────────────────────────────────────┐
│ Lexer / preprocessor (Boost.Wave), mode = Rez or DeRez        │
│   - case-insensitive semantics, keyword/identifier handling   │
│   - defines rez/derez, true/false                             │
└──────────────────────────────┬───────────────────────────────┘
                               │
┌──────────────────────────────▼───────────────────────────────┐
│ Parser                                                       │
│   - schema AST (TypeDefinition)                              │
│   - data AST (TreeExpr / ResourceNode, separators preserved) │
│   - expression AST                                           │
└──────────────────────────────┬───────────────────────────────┘
                               │
┌──────────────────────────────▼───────────────────────────────┐
│ Symbolic core                                                │
│   - Sym (lazy int/string/position, memoized, cycle-checked)  │
│   - EvalContext (labels, counts, indices, peeks, diagnostics)│
│   - eval(expr) -> value or failure                           │
└───────────────┬──────────────────────────────┬───────────────┘
                │                              │
┌───────────────▼──────────────┐  ┌────────────▼───────────────┐
│ Rez driver                   │  │ DeRez driver               │
│  - instantiate schema+data   │  │  - decode blob against     │
│    into a Layout tree        │  │    schema, choose structure│
│  - resolve sizes/labels      │  │  - build a data tree       │
│  - materialize bit string    │  │  - invert $$CountOf, match │
│                              │  │    keys, handle open arrays│
└──────────────────────────────┘  └────────────┬───────────────┘
                                               │
                                  ┌────────────▼───────────────┐
                                  │ Printer (Rez syntax)       │
                                  │ + round-trip self-check    │
                                  └────────────────────────────┘
```

### 7.2 Symbolic values and the dependency graph

The user's intuition maps directly:

- **Tree of unknown length**: each `LayoutNode` has a symbolic `size`
  (bits) and symbolic `start` (bits). Children of a `Concat`/`Repeat` are
  ordered; a label is a reference to a position = `start` + prefix sums.
- **Unknown content**: each field/content node has a symbolic value (int or
  string). For Rez the value expression comes from the data tree; for DeRez
  the value is filled from the blob.
- **Dependency graph**: computing a symbol may force other symbols. Keep a
  per-symbol state and a dependency stack.

Sketch:

```cpp
enum class SymState { Unknown, Evaluating, Known, Failed };

struct Sym {
    SymState state = SymState::Unknown;
    Value value;                      // int32_t or std::string
    std::function<Value(EvalCtx&)> compute;
    SourceLocation loc;
    // diagnostics: call chain for cycle reports
};

Value force(Sym& s, EvalCtx& ctx) {
    switch (s.state) {
    case Known: return s.value;
    case Failed: throw EvalFailure();
    case Evaluating:
        ctx.reportCycle(s);           // includes the dependency stack
        throw EvalFailure();
    case Unknown:
        s.state = Evaluating;
        ctx.push(&s);
        try {
            s.value = s.compute(ctx);
            s.state = Known;
            ctx.pop();
        } catch (...) {
            s.state = Failed;
            ctx.pop();
            throw;
        }
        return s.value;
    }
}
```

`EvalCtx` holds:

```cpp
struct EvalCtx {
    Layout& layout;
    Subscripts currentSubscripts;         // for labels/CountOf in arrays
    std::map<ArrayKey, Sym*> arrayCounts;
    std::map<ArrayKey, int> arrayIndices;
    std::map<LabelKey, Sym*> labelPositions;
    BitProvider* content;                 // Rez: symbolic content; DeRez: blob
    Diagnostics& diags;
    std::vector<Sym*> stack;
};
```

Expression evaluation is a straightforward recursive interpreter over the
existing expression AST, but every integer is forced through `Sym`:

- `IntLit`/`StringLit`: constants.
- `NamedValue`: field-local lookup.
- `LabelRef`: `labelPositions[key]`, forcing its position.
- `CountOf(A)`: `arrayCounts[(A, subscripts)]` (Rez: a constant structural
  count; DeRez: a constraint symbol).
- `ArrayIndex(A)`: `arrayIndices[A]` (known in both directions).
- `Peek(...)`: `content->readBits(force(position) + offset, width)`.
- `ResourceSize`: the start position of the node being evaluated (Rez) or the
  total size (DeRez).
- `ReadFile`/`ResourceRef`/`Format`/...: external values.

### 7.3 Layout tree (Rez instance tree)

```cpp
struct LayoutNode {
    SourceLocation loc;
    SymId size;                   // the only independent layout quantity
    // No SymId start: positions are derived (prefix sums / anchors).
    virtual void emit(BitWriter&, EvalCtx&) = 0;
};

struct Concat : LayoutNode {              // field list / array element
    std::vector<NodeId> children;         // fields, labels, nested arrays
    // start(c_i) = start(this) + sum_{j<i} size(c_j)
};

struct Field : LayoutNode {               // one simple field
    FieldKind kind;                       // int/bitstring/string/...
    SymId width;                          // fixed or symbolic
    SymId value;                          // int or string
    StringInfo string;                    // kind, declared length, content
};

struct Repeat : LayoutNode {              // array
    std::string name;                     // may be empty
    std::optional<SymId> declaredCount;
    std::vector<NodeId> elements;         // each a Concat
    SymId count;                          // structural count (Rez)
};

struct Choice : LayoutNode {              // switch
    std::string tag;
    NodeId selectedCase;
};

struct Align : LayoutNode { int boundaryBits; };
struct Fill  : LayoutNode { SymId bits; };
```

#### 7.3.1 Positions are derived, not independent

Your intuition is correct: **`start` should not be a symbolic variable stored
on every node.** Each node has exactly one independent layout quantity, its
symbolic `size` (in bits). Positions are terms built from sizes:

- Two implicit anchors: `RootStart = 0` (known in both directions) and
  `RootEnd = resourceBits` (known in DeRez; in Rez it is whatever the total
  size resolves to).
- A node occupies a range `[start, end)`, with `end = start + size`.
- For a sequence with children `c_0..c_{n-1}`:
  ```
  start(c_0)   = start(sequence)
  start(c_i)   = start(c_{i-1}) + size(c_{i-1})
  end(sequence) = end(c_{n-1})
  ```
  Equivalently, `start(c_i) = start(sequence) + sum_{j<i} size(c_j)`.
- If a sequence is the first child of its parent, its start inherits the
  parent's start; if it is the last child, its end inherits the parent's end.
  The prefix-sum relation is unchanged; only which anchor is initially known
  differs. The backward form is the mirror image:
  ```
  end(c_i) = end(sequence) - sum_{j>i} size(c_j)
  ```
- A label is a **position term** (an anchor plus a prefix sum), not a stored
  integer. `peek` consumes such a term. `align` is a function of the term.
- `size` can be solved from either side:
  `size(node) = end(node) - start(node)`. If the end is anchored (e.g. the
  node extends to the resource end), the size is solved backwards; if the
  start is anchored, forwards. These are the same equation, so the model is
  symmetric in start and end.

Why this matters for DeRez: both `RootStart` and `RootEnd` are known, so a
structure that extends to the end of the resource can be decoded from the
end backwards. For example, in EVIL (§5.6) the array's start is fixed by the
trailing `SomeLabel` value, while its end is fixed by the resource end (or by
the next field); the two anchors meet and determine the count. A start-only
model would have to guess or fall back to `data`.

The earlier sketch's `Sym start` was a memoized convenience, not a source of
truth. Keeping it as an independent symbol would duplicate information and
risk inconsistency (exactly the failure mode of the current two-pass engine).
Implementation plan:

- Store `SymId size` per node.
- Compute positions on demand as prefix sums and memoize them (a cache, not a
  second source of truth).
- Keep a table of known anchors/equations; a range may be constrained from
  either end.
- In a data-oriented arena, store a child range plus either a parent/index or
  enough structure to compute the prefix sum efficiently.

```cpp
// Derived position of child i of a sequence (memoized prefix sum).
SymId startOf(NodeId parent, size_t i);
SymId sizeOf(NodeId n);
```

Label position = `startOf(sequence, indexAfterTheLabelField)`.

Instantiation (Rez) is a recursive walk of schema × data tree:

- `FieldList`: consume data items for fields that need values; for
  `needsValue() == false`, evaluate the constant immediately (no input).
- `ArrayField`: split the data tree into elements. Because the data tree now
  preserves separators and nested groups, element boundaries are explicit.
  Build one `Concat` per element, with an `arrayIndices[name] = i+1`.
  `count` = number of elements.
- `SwitchField`: select the case by the data tag (`CaseExpr`).
- `LabelField`: record the current position.
- Simple fields: build content/width and value symbols.

Sizes:

- Fixed ints/booleans/bitstrings: `width`.
- `point`/`rect`: `2*16`/`4*16`.
- `string`: with a length expression: resolved length (fall back to content
  length for underdetermined/tautological expressions); without: content
  length.
- `pstring`/`wstring`: `(length + 1) * 8` / `(length + 2) * 8`.
- `cstring`: `length * 8`, where content includes the terminating NUL or the
  declared length forces it.
- `Repeat`: sum of element sizes.
- `Concat`: sum of children.
- `Align`: padding to the next boundary, computed from the derived start
  position (`(boundary - start % boundary) % boundary`).

A clean way to evaluate the derived positions lazily:

```cpp
// start(c_i) = start(parent) + sum_{j<i} size(c_j), memoized
SymId startOf(NodeId parent, size_t i);

SymId sizeOf(NodeId n);
```

Label position = `startOf(concat, indexAfterLabelField)`.

`peek`/content provider for Rez:

```cpp
Value BitProvider::readBits(int64_t pos, int n, EvalCtx& ctx) {
    // Find the node(s) covering [pos, pos+n).
    // For a Field: evaluate its value symbol and extract the requested bits.
    // For Fill: zeros.
    // For Repeat/Concat: recurse into the child containing pos.
    // If the range spans children, concatenate bits.
    // If the size/start is not yet resolvable, force it; cycles are detected.
}
```

In practice the peek range is at most 32 bits and is usually wholly inside one
field. The generic spanning implementation is still worth having.

Materialization:

1. Force `sizeOf(root)`. If it fails, report errors and stop (no partial
   giant allocation).
2. Validate `0 <= size` and an overflow guard (`size <= max_resource_bits`).
3. Allocate `BitWriter` with `reserve(size)`.
4. Emit recursively. Values are forced as needed. Content peeks read from the
   writer's already-written bits or from the symbolic content provider (the
   latter also permits forward peeks, beyond Apple's documented restriction).
5. Verify the final write position equals the forced size.

This removes the fixed pass count entirely and makes the FONT schema compute
correctly: `RowWords` and `Height` are ordinary known values, the label
positions resolve, and the length is 288.

### 7.4 Handling cycles and underdetermined lengths

- A **hard cycle** (size of X depends on size of Y which depends on size of X,
  or a value cycle used in a size) is a diagnostic with the dependency chain,
  never a silent 0.
- The `ppat` idiom:

  ```rez
  PixelData:
      hex string [(ColorTable - PixelData) / 8];
  ColorTable:
      ...
  ```

  gives the equation `L = L` inside the string's size computation. It has no
  unique solution. In Rez, the supplied content length is the sensible base:
  if the declared length expression depends on the size of the very string
  being sized, ignore the constraint and use the content length (then optionally
  warn). This matches the manual's "truncate or pad the supplied data" framing
  and makes real files compile.
- In DeRez, an unresolvable length is a decode failure -> fall back to a
  `data` statement for that resource (which the manual explicitly allows and
  which `Collections.r` documents as the expected behavior for `flac`).
- For strings with a resolvable declared length, keep the documented
  truncate/pad semantics.

### 7.5 Sizing and overflow guards

- Use 64-bit bit counts; detect overflow in sums/products.
- Reject negative sizes.
- Put a configurable maximum resource size, defaulting to **16 MB** (the
  classic Mac resource-file limit), and emit a clear diagnostic when a
  computed size exceeds it. This alone would have turned issue #250 into an
  error instead of a hang. Keep the limit overridable for experimentation.
- Never let `nBits == 0` reach `1 << (nBits-1)`; handle zero-width fields
  explicitly.

### 7.6 Parser/AST changes needed

1. Preserve **resource-body structure and separators**:
   ```cpp
   struct ArrayData { std::vector<Element> elements; };
   struct Element   { std::vector<Item> items; bool terminatedBySemicolon; };
   struct CaseData  { std::string tag; CompoundData body; };
   ```
   This is required for `{;}`, `{,}`, DeRez round-tripping, and robust
   variable-arity elements.
2. Add a mode to the lexer/preprocessor (`Rez` vs `DeRez`), define the
   lower-case `rez`/`derez` macros, and handle macro case-insensitivity
   (or define both spellings as needed).
3. Add `cstring` and the `decimal`/`octal` radix tokens.
4. Make identifiers context-sensitive: allow keyword tokens (`or`, `and`,
   `read`, `write`, ...) in identifier positions (named values, case tags,
   array names, label names). Options: a `%type <std::string> identifier`
   nonterminal that accepts all keyword tokens; or a lexer mode; or emit all
   keywords as `IDENTIFIER` and let the parser do keyword matching.
5. Add expression operators `%`, `>`, `>=`, `<`, `<=`, `!`, `&&`, `||`.
6. Extend string escapes to the full manual set (`\b`, `\f`, `\v`, `\?`,
   `\'`, `\"`, decimal/binary).
7. Add `$$PackedSize`, `$$ResourceSize`, `$$Resource`, `$$Format`, and the
   environment variables (at least parse them; implement what is needed).
8. Allow `$$CountOf` arguments/subscripts.
9. Parse the remaining statements (`include`, `read`, `change`, `delete`) or
   explicitly reject them with good diagnostics; DeRez ignores them anyway.
10. Fix `wstring` token mapping.
11. Attach source locations to all AST nodes (needed for good cycle
    diagnostics).
12. Avoid evaluating resource IDs/names at parse time; evaluate them in a
    context (usually constant-only) with proper diagnostics.
13. Normalise our own sample files to Apple syntax where they currently rely
    on our superset (notably top-level semicolons -> commas), while keeping
    the parser permissive. This lets us use Apple Rez/DeRez as a differential
    oracle on our corpus without rewriting inputs on the fly. **Done in
    `0d1a863613`.**

### 7.7 DeRez design

DeRez is the inverse driver. It does not need the full symbolic layout of an
unknown resource; it can decode mostly left-to-right because:

- peek functions require their labels to occur lexically before them;
- string/array sizes typically depend on already-decoded values;
- labels used in computed fields may be forward, but those values are *read
  from the blob*, so they are not needed to determine the layout.

Where left-to-right is not enough, use equations (pre-array `$$CountOf` or
label differences) and bounded backtracking (post-array constraints); see
§7.7.1.

Design: a recursive decoder over `(schemaNode, bitPosition, scopeEnd)` that
produces a data tree and records positions.

```cpp
struct DeRezCtx {
    BitReader reader;                 // whole resource
    int64_t pos;                      // current bit position
    Subscripts subscripts;
    std::map<LabelKey, int64_t> labels;
    std::map<ArrayKey, std::optional<int>> counts;
    Diagnostics& diags;
};
```

Decode rules:

- **Simple field needing a value**: resolve width (from the schema and already
  known values), read that many bits. Interpret signed/unsigned according to
  `unsigned`; try to match a named value (emit the name); otherwise emit a
  numeric literal using the declared radix (`hex`, `literal`, `binary`, ...).
  Advance.
- **Constant/default field** (`= expr`): skip its width; optionally verify the
  observed value equals the computed expression (which may use forward
  labels; verification can be deferred or skipped). Emit nothing.
- **`key` field**: constant; used for switch selection (see below).
- **`char`**: read 8 bits; emit as a 1-char string (or a named string value).
- **`pstring`**: read the length byte; read that many bytes. If a declared
  length `[n]` exists, respect it (the stored length is still n; if the value
  differs, it indicates malformed data). Emit a string.
- **`wstring`**: same with a 2-byte length.
- **`cstring`**: scan to NUL (bounded by the enclosing end).
- **`string[n]`**: read n bytes. **`string`/`hex string` without `[n]`**:
  consume to the end of the enclosing scope. This is only unambiguous at the
  end of the resource/array; otherwise the schema author is expected to use
  a length or the `#if derez` variant.
- **`hex string`**: read `[n]` bytes (or to end), emit `$"..."` with spaces.
- **`point`/`rect`**: read 2/4 ints; emit `{...}`.
- **`fill`/`align`**: skip the bits (fill count is known; align depends on
  `pos`). Do not emit data.
- **`LabelField`**: record `labels[(name, subscripts)] = pos`.
- **`ArrayField`**:
  - If `[expr]` is present: evaluate it (all dependencies must be backward
    or known); decode exactly that many elements.
  - Else if the array is named and a count has been bound (see CountOf
    inversion): use it.
  - Else open-ended: decode elements until the enclosing scope cannot fit
    another element / a continuation succeeds. Use bounded backtracking.
  - For each element push a subscript, set `arrayIndices[name] = i+1`,
    recurse, pop.
- **`SwitchField`**: select a case:
  - For each case, locate its `key` field's position by walking the case's
    fields (skipping sizes; this may require evaluating sizes that depend on
    known values).
  - Read the key bits and compare with the case's constant expression.
  - Choose the matching case; if none/multiple, fail or use backtracking.
  - Nested switches recurse naturally.
- **`$$CountOf` recovery**: when a field that needs a value has a `value`
  expression referencing `$$CountOf(A)` (e.g. `= $$CountOf(A) - 1`,
  `= $$CountOf(A) * 4 + 10`), the observed field value gives an equation in
  the unknown count. Solve for the count:
  - Implement an inverter for a restricted algebra (single `CountOf` term,
    addition/subtraction/multiplication/division/shift by constants).
  - For unrecognized forms, try candidate counts in a bounded range and
    check the equation, or fall back to open-ended decoding and verify.
  - Bind the count for the matching array instance/subscript path.
  - `$$ArrayIndex` in such expressions is known from the loop, so it is just
    a value.
  - `$$CountOf` with subscripts (`CountOf(A[i])`) binds the instance for that
    subscript path.
- **Verification**: after decoding, verify the entire resource was consumed
  exactly and all constant/key checks passed. For extra safety, recompile the
  produced data tree with the Rez engine and compare the bytes to the input
  (a "round-trip oracle"). If anything fails, emit
  `data 'TYPE' (id) { $"..." };` instead.

### 7.7.1 Equations, labels, and $$CountOf (the user's suggested model)

This is the key idea for a DeRez that is *better* than Apple's:

- Treat label positions as first-class symbolic values. At the start of
  decoding, the implicit **begin-of-resource** label (`0`) and
  **end-of-resource** label (`resourceBits`) are known.
- Every decoded field establishes `fieldEnd = fieldStart + size`.
- An array's extent is `arrayEnd - arrayStart`, and its element count is the
  extent divided by the element size (constant, or sum of variable sizes).
  `$$CountOf(A)` is a symbol tied to that count.
- A field whose value expression is `= f(labels, CountOf(...))` still exists
  in the blob. Its **observed value** is an equation. Examples:
  - `integer = (End - Start) / 16` with observed value `N` gives
    `End = Start + 16*N`. If `Start` is known (pre-array label), this fixes the
    forward label `End` *before* decoding the array.
  - `integer = $$CountOf(A) - 1` with observed value `N` gives
    `CountOf(A) = N + 1`.
  - `integer = $$CountOf(A) * $$CountOf(A)` with observed value `N` gives a
    quadratic in one unknown; a bounded search over plausible counts solves it.
- Equations can be solved by:
  1. restricted algebraic inversion for the common forms, and/or
  2. a bounded trial over candidate counts/extents, evaluating the expression
     and comparing with the observed value.
  Multiple unknown `$$CountOf` symbols in one equation are not solvable in
  isolation; fall back to `data` (Apple does the same; see §9.4).
- Post-array equations are checked after the array is decoded; if they fail,
  backtrack/choose another extent.
- **Read equations without decoding the whole prefix/suffix.** If a leaf
  field's position is determined by an anchor, read its bits directly from the
  blob. For example, a trailing integer is the last field, so its position is
  `RootEnd - size(field)`; peek those bits before decoding the variable-length
  string/array. This is how EVIL is solved: read the trailing `SomeLabel` value
  (`8N`) from the end, solve for N, then decode the string and array from the
  start. A pre-array count field anchored to the start works the same way.
  This "anchored peek" is a required DeRez capability, not an optimization;
  without it, equations that need a field on the other side of an unknown-size
  region cannot be evaluated.

This model explains both observed Apple behaviors and the old `lb1`/`lb6`
failures: Apple solves pre-array `$$CountOf` equations but not pre-array
*general* forward-label equations. **Decision (2026-10-18): we will exceed
Apple and support the general case** when the equation is solvable (one
unknown / a bounded search). Multiple unknowns still fall back to `data`.

Open-ended array decoding deserves emphasis. MENU is the canonical example:

```rez
type 'MENU' {
    integer;
    fill word[2];
    integer textMenuProc = 0;
    fill word;
    unsigned hex bitstring[31] allEnabled = 0x7FFFFFFF;
    boolean disabled, enabled;
    pstring apple = "\0x14";
    wide array {
        pstring;
        byte noIcon;
        char noKey = "\0x00", hierarchicalMenu = "\0x1B";
        char noMark = "\0x00", check = "\0x12";
        fill bit;
        unsigned bitstring[7] plain;
    };
    byte = 0;
};
```

The item array has no explicit count. The final `byte = 0` is the terminator.
A decoder must stop before consuming the terminator. This can work greedily
(minimum item size is 5 bytes: one pstring length byte + icon + key + mark +
style), but schemas with variable-size elements and following fields need
lookahead/backtracking. A general `decodeNode(schema, pos, end, continuation)`
with memoization over `(node identity, pos)` is the robust approach; start
with a greedy decoder and add backtracking only where needed.

Observed Apple DeRez heuristics (full experiment log in §9.4):

- `MENU` decompiles correctly. Its anonymous open-ended item array is
  followed by a one-byte constant; the minimum item size is 5 bytes, so the
  terminator cannot be mistaken for another item. This is the common case and
  a greedy decoder suffices.
- A synthetic anonymous open-ended array followed by a field
  (`array { pstring; }; integer = 0;`) falls back to `data`, even though the
  trailing constant is 2 bytes. Apple's heuristic is conservative.
- A *named* open-ended array followed by a value-consuming field is parsed
  (e.g. `array A { integer; }; integer;`), but a named open-ended array at
  the end can be truncated (Apple emits an "Extra bytes follow" comment).
- So exact parity is not worth chasing; aim for a correct backtracking decoder
  with a `data` fallback. Emitting a `data` statement is always correct.

### 7.7.2 Minimal DeRez scaffolding (first deliverable)

Before any typed decompilation, ship a DeRez that only emits `data`:

1. Read the resource file (`ResourceFile` already supports the formats).
2. For each resource, print a `data` statement with the correct type, ID,
   name, attributes, and a `$"..."` hex string.
3. Recompiling that output with our Rez must produce byte-identical resource
   data. This is the round-trip contract, and it is independent of type
   definitions and of any heuristics.
4. Add `-only`/`-skip` filtering later; command-line compatibility with Apple
   is explicitly a non-goal.

This gives us an end-to-end DeRez harness, a golden-test generator, and a
correct fallback for every later typed case. Then typed decompilation is
added per schema, with `data` emitted whenever decoding fails or is ambiguous.

#### Step 0 implementation status

**Implemented** (2026-10-19) in `Rez/DeRez.cc`:

- `DeRez [options] resource-file` reads via `ResourceFile` (autodetect: raw
  resource forks, AppleSingle/AppleDouble, MacBinary, etc.) and writes to
  stdout or `-o file`.
- Output is one `data 'TYPE' (id [, "name"] [, attrs]) { $"..." };` per
  resource. Long data is split into 16-byte hex lines; empty data is `{ }`.
- Resource names are escaped (`"`, backslash, control/high-bit bytes use
  `\0xXX`), so arbitrary Pascal-string names round-trip.
- Attributes are decoded to keywords where possible: `sysheap`, `purgeable`,
  `locked`, `protected`, `preload`, `changed`. Any remaining bits (the
  reserved 0x01/0x80 bits) are emitted as a numeric literal, OR-ed with the
  keywords (e.g. `purgeable, 0x81`). Zero bits are omitted.
- Type codes are printed as char literals when all four bytes are printable
  ASCII, otherwise as a numeric literal (e.g. `0x80000001`).

Two small Rez parser extensions were needed for the round-trip contract:

- `res_type` accepts `INTLIT` as well as `CHARLIT`, so numeric type codes can
  be recompiled.
- `resource_attributes` accepts `INTLIT`, OR-ing the value into the attribute
  byte, so numeric attributes can be recompiled.

Regression test: `Rez/Test/DeRezRoundTrip.cmake` (CTest name
`DeRezRoundTrip`) compiles `Rez/Test/DeRezRoundTrip.r`, DeRezzes it, recompiles
the output, DeRezzes again, and compares the two texts. The fixture covers
printable/numeric type codes, high-bit type codes, names with quotes /
backslashes / high-bit bytes, numeric attributes including 0x81, empty data,
and a negative ID. Manual round-trips also succeeded for the built
`dialog.r.rsrc.bin`, `WDEF`, `wdefshell.r`, `LauncherIcon.r` and
`HelloWorld.APPL` resources.

Apple compatibility: the Step 0 output was also fed to Apple Rez on the
emulator (both the edge-case fixture and the full `dialog.r` resource set).
Apple accepts the standard keywords (`sysheap`, `purgeable`, `locked`,
`protected`, `preload`) and numeric-only attributes. Two Apple Rez quirks to
be aware of: it rejects the `changed` keyword (although Apple DeRez displays
it), and it does not accept a numeric attribute mixed with keywords. Our Rez
accepts both forms, so the round-trip contract is unaffected; the output is
still useful for differential testing of the common attributes, but resources
with `changed`/reserved bits may not recompile with Apple Rez.

Not yet implemented (deliberately): `-only`/`-skip`, typed decompilation, type
files, and data-fork output. The output uses `data` statements only.

Formatting output (for the later typed DeRez):

- Emit `resource 'TYPE' (id, name?, attrs?) { ... };`.
- Use named values when they match, numeric literals otherwise (respect
  `hex`, `literal`, `binary`, `unsigned`).
- Omit constants/defaults (`= expr`) and `key` fields, exactly as MPW DeRez
  does (the FONT decompilation in issue #250 omits the computed `Offset`).
- Arrays: `{ ... }` with commas; use semicolons to delimit elements that have
  no value-consuming fields. Indentation/`wide` affects layout only.
- Strings: MacRoman-safe escaping; `$"..."` for hex strings; adjacent strings
  may be concatenated for long text.
- Fallback `data` statement is the correctness guarantee.

### 7.8 What stays the same

- `ResourceFiles` (`Resource`, `Resources`, `ResourceFile`) output layer.
- The overall parser technology (Bison) and expression AST can be reused.
- The public command-line interface can be preserved; option names may need
  to grow (`-only`, `-skip`, etc. for DeRez).

### 7.9 Data-oriented shapes (for review)

Wolfgang prefers a data-oriented design, with a review of the concrete shapes.
The following is a starting point, not a final API. The intent is to keep the
new core small and inspectable and to separate the essential rewrite from the
"nice-to-have" language coverage.

Note: §7.2/§7.3 use virtual classes and `std::function` for exposition. The
intended implementation is the data-oriented variant in this section
(`std::variant` nodes/computations, arenas, typed IDs); where they differ,
§7.9 wins.

#### 7.9.0 Language standard: C++20

Wolfgang approved bumping the requirement to **C++20** and asked for it as a
separate commit. Done in `c4310bf8b4` ("Bump C++ standard to C++20"): the
global `CMAKE_CXX_STANDARD` in the root `CMakeLists.txt` is now 20.

Validation at the time of the bump:

- host build (`build-host`, GCC 14.3): Rez target builds and `RezUnitTests`
  pass;
- target build (`build-target-ppc`, powerpc GCC 16.1): `HelloWorld_APPL`
  builds successfully;
- a standalone `-std=gnu++20` compile with the cross compiler succeeds.

Note: the 68K/PPC cross-builds share this global setting. The current toolchain
is GCC 16.1, which supports C++20. If an older cross-compiler is reintroduced,
scope the standard to the host branch or to individual targets instead of
reverting the global bump.

C++20 features worth using:

- defaulted `operator<=>` (plus defaulted `operator==`) for strong IDs;
- concepts/`requires` to keep arena/ID helpers type-safe;
- `[[nodiscard]]`, `constexpr`, `std::span` for ranges where useful;
- designated initializers for the data-oriented structs (where readable).

Avoid depending on `std::format` unless the host compiler baseline is checked;
a small `operator<<`/`std::ostream` helper is enough for diagnostics. The
current host build here uses GCC 14, but macOS/Clang users may be older.

#### 7.9.1 Arenas and non-interconvertible IDs

Plain `using ExprId = uint32_t;` etc. is a bug magnet: all IDs are silently
interchangeable. Use a **tagged strong ID** so mixing them is a compile error,
while keeping zero runtime overhead:

```cpp
#include <cstdint>
#include <functional>

template<class Tag>
struct Id {
    using Rep = std::uint32_t;
    static constexpr Rep invalidRep = ~Rep{0};

    Rep value = invalidRep;

    constexpr Id() = default;
    constexpr explicit Id(Rep v) : value(v) {}

    constexpr bool valid() const { return value != invalidRep; }

    friend constexpr bool operator==(Id, Id) = default;   // C++20
    friend constexpr auto operator<=>(Id, Id) = default;  // C++20
};

struct ExprTag; struct SymTag; struct NodeTag; struct FieldTag; struct DataTag;
using ExprId  = Id<ExprTag>;
using SymId   = Id<SymTag>;
using NodeId  = Id<NodeTag>;
using FieldId = Id<FieldTag>;
using DataId  = Id<DataTag>;
```

Key properties:

- The constructor is `explicit`; there is no `operator uint32_t()`. You cannot
  accidentally pass an `int` or a different ID type.
- `Arena<ExprTag, Expr>::operator[]` takes `ExprId`, so `exprs[symId]` does not
  compile. Only an explicit `static_cast` (which is greppable) bypasses this.
- IDs are trivially copyable and standard-layout. `Id{}` means "invalid"; use
  `valid()` or `std::optional<Id<...>>` for optional references.
- Add a `std::hash<Id<Tag>>` specialization if IDs are used as keys, and an
  `operator<<` that prints e.g. `Node#3` for diagnostics.

Arena pattern:

```cpp
template<class Tag, class T>
class Arena {
public:
    using IdType = Id<Tag>;

    IdType add(T value) {
        IdType id{static_cast<std::uint32_t>(items_.size())};
        items_.push_back(std::move(value));
        return id;
    }

    T& operator[](IdType id) {
        assert(id.valid() && id.value < items_.size());
        return items_[id.value];
    }
    const T& operator[](IdType id) const {
        assert(id.valid() && id.value < items_.size());
        return items_[id.value];
    }

    std::uint32_t size() const { return static_cast<std::uint32_t>(items_.size()); }

    // Iteration must yield typed IDs, not indices.
    template<class F>
    void forEach(F&& f) {
        for (std::uint32_t i = 0; i < items_.size(); ++i)
            f(IdType{i}, items_[i]);
    }

private:
    std::vector<T> items_;
};
```

Do **not** provide `operator[](std::size_t)` on the arena; that reintroduces
the mixing bug. If a raw index is genuinely needed, make the caller construct
`IdType{i}` explicitly.

#### 7.9.1.1 Following IDs and building trees

- Following an ID is just `arena[id]`; the typed ID selects the right arena at
  compile time.
- **Build children before parents (post-order).** A parent needs the IDs of its
  direct children, but those children are *not* contiguous in the item arena:
  building child 1 appends its whole subtree, so child 2's root is separated
  from child 1's root by child 2's descendants. The earlier draft's claim that
  `Range{first, count}` into the node/field arena covers the direct children
  was wrong.
- Store direct children in a separate **ID-list arena**:
  ```cpp
  // Item arena: every node/field, any nesting order.
  Arena<NodeTag, Node> nodes;

  // Direct children, grouped per parent.
  std::vector<NodeId> childIds;

  struct IdRange {
      std::uint32_t first = 0;   // index into childIds
      std::uint32_t count = 0;
      bool empty() const { return count == 0; }
  };

  struct Node {
      IdRange children;
      // ...
  };

  // Building a sequence:
  auto first = childIds.size();
  for (child : children)          // children already built
      childIds.push_back(child);
  auto count = childIds.size() - first;
  return nodes.add(Node{..., IdRange{first, count}});
  ```
  `IdRange` is not an `Id`, so it cannot be passed where an ID is expected. It
  also cannot be indexed without the owning arena, which keeps the two
  namespaces separate.
- The same pattern applies to schema field lists:
  ```cpp
  std::vector<FieldId> fieldChildren;
  struct FieldRange { std::uint32_t first, count; };
  struct TypeDefinition { FieldRange fields; };
  ```
  A list's direct fields are appended to `fieldChildren` when the list is
  closed. Nested arrays/switches store their own `FieldRange`; they do not
  disturb the parent's range.
- If a forward reference is unavoidable, either build in two phases or add
  `reserve()`/`set()` to the arena:
  ```cpp
  IdType reserve() {
      IdType id{static_cast<std::uint32_t>(items_.size())};
      items_.emplace_back();       // requires default-constructible T
      return id;
  }
  ```
  Prefer two-phase construction; `reserve` is easy to misuse.
- IDs are stable across `std::vector` reallocation because they are indices,
  but **references/pointers into the arena are not**. Always store IDs.
- Strong tags prevent mixing *kinds* of IDs, not *instances*: a `NodeId` from
  one `ResourceInstance` can still accidentally index another. Keep per-instance
  arenas inside `ResourceInstance` and the shared parse arenas inside
  `Program`, and do not expose IDs across those boundaries. If that becomes a
  practical concern, add a debug-only instance/generation field to the handle.
  Generational handles are only necessary if arena slots are reused; our arenas
  are append-only.

Alternative: `enum class NodeId : std::uint32_t {};` is also non-interconvertible
and zero-overhead, but requires casts for indexing/arithmetic and cannot carry
member helpers. The tagged `Id<Tag>` template is more ergonomic and is the
recommended pattern here.

#### 7.9.2 Expressions

```cpp
enum class ExprKind {
    IntLit, StringLit,
    Add, Sub, Mul, Div, Mod, Shl, Shr, BitAnd, BitOr, BitXor,
    Eq, Ne, Lt, Le, Gt, Ge, LogicalAnd, LogicalOr,
    Neg, BitNot, LogicalNot,
    Concat,                     // string concatenation
    Identifier,                 // with subscript ExprIds
    CountOf, ArrayIndex,
    Peek,                       // byte/word/long/bitfield
    ReadFile, ResourceRef, Format, ResourceSize,
};

struct Expr {
    ExprKind kind;
    SourceLocation loc;
    std::vector<ExprId> args;   // operands/subscripts/function args
    int32_t intValue = 0;       // for IntLit
    std::string text;           // for StringLit / Identifier / file name
};

using ExprArena = Arena<ExprTag, Expr>;
```

This replaces the `Expression` class hierarchy. Evaluation is a free function
`Value eval(ExprId, EvalCtx&)` over a `switch(expr.kind)`.

#### 7.9.3 Schema AST

Recursive field lists are represented by **ranges into one flat field
arena**, not by nested `std::vector<Field>` members. This avoids the classic
recursive-`std::variant` incomplete-type problem and keeps the AST compact.

```cpp
enum class SimpleType {
    Boolean, Bitstring, Byte, Integer, Longint, Char,
    Pstring, Wstring, CString, String, HexString,
    Point, Rect,
};

struct SimpleField {
    SimpleType type;
    FieldAttrs attrs;                 // hex/literal/binary/unsigned/key/wide
    ExprId width = noExpr;            // bitstring length / string length
    ExprId value = noExpr;            // anonymous `= expr` (no input)
    std::vector<NamedValue> names;    // name -> ExprId, in declaration order
    SourceLocation loc;
};

struct ArrayField {
    std::string name;                 // empty if anonymous
    ExprId count = noExpr;            // `[expr]`, or noExpr
    bool wide = false;
    FieldRange fields;                // element schema (indices into arena)
    SourceLocation loc;
};

struct SwitchField {
    struct Case { std::string name; FieldRange fields; SourceLocation loc; };
    std::vector<Case> cases;
};

struct LabelField { std::string name; SourceLocation loc; };
struct FillField  { FillUnit unit; ExprId count = noExpr; SourceLocation loc; };
struct AlignField { FillUnit unit; SourceLocation loc; };

using Field = std::variant<SimpleField, ArrayField, SwitchField,
                           LabelField, FillField, AlignField>;
using FieldArena = Arena<FieldTag, Field>;
struct TypeDefinition { FieldRange fields; };
```

`FieldRange` indexes the `Program::fieldChildren` ID list, not the field
arena itself. The parser appends each list's direct fields to that list when
the list is closed; nested arrays/switches store their own ranges. Direct
children are therefore contiguous in `fieldChildren`, while the field records
themselves may be in any order.

#### 7.9.4 Resource data tree (Rez input)

Preserve element boundaries and separators. Use arenas/IDs for the recursive
parts:

```cpp
using CompoundId = uint32_t;

enum class ValueKind { Int, String, Compound, Case, Expr };
struct Value {
    ValueKind kind;
    int32_t intValue = 0;
    std::string text;
    ExprId expr = noExpr;             // symbolic value
    CompoundId compound = noCompound; // nested `{...}`
    SourceLocation loc;
};

struct DataItem {
    Value value;
    bool followedByComma = false;
    bool followedBySemicolon = false;
};

struct CompoundData {
    std::vector<DataItem> items;      // delimiters recorded per item
};

struct CaseData { std::string tag; CompoundId body; };
struct DataArena {
    std::vector<CompoundData> compounds;
    std::vector<CaseData> cases;
};
```

Instantiation of an array groups items into elements according to the
schema's value-consuming fields and the recorded delimiters; this can now
distinguish 0, 1, and 2 empty/all-constant elements.

#### 7.9.5 Symbols and layout

```cpp
enum class SymState { Unknown, Evaluating, Known, Failed };

struct Sym {
    SymState state = SymState::Unknown;
    Value value;                       // int32_t or string
    Computation comp;                  // what to compute, as data
    std::vector<SymId> deps;           // for diagnostics/introspection
    SourceLocation loc;
};

struct SymTable { Arena<SymTag, Sym> syms; };
```

`Computation` is a `std::variant` of small structs (`Constant`, `Add`, `Label`,
`CountOf`, `ArrayIndex`, `Peek`, `FieldValue`, `StringLength`, `NodeSize`, ...).
This makes the dependency graph explicit and dumpable (`--dump-ir`), which the
current `std::function`/virtual approach cannot do.

Layout nodes:

```cpp
enum class NodeKind { Sequence, IntField, StringField, Array, Switch, Fill, Align };

struct Node {
    NodeKind kind;
    SymId size;                        // the only independent layout quantity
    // position/start is derived from anchors + prefix sums, not stored here
    IdRange children;                  // range into ResourceInstance::childIds
    // field-specific indices/ids: value sym, width sym, element nodes, etc.
};

using LayoutArena = Arena<NodeTag, Node>;
```

Positions are represented as `Position` terms, not as integers or as stored
node fields:

```cpp
enum class Anchor { RootStart, RootEnd, NodeStart, NodeEnd, Label };
struct Position {
    Anchor anchor;
    NodeId node = noNode;              // for NodeStart/NodeEnd
    LabelKey label;                    // for Label
    // plus an optional prefix-sum offset (or keep it as a separate SymId)
    SymId offset = noSym;
};
```

The position relations are added to the same dependency graph:

```
start(root)   = RootStart (0)
end(root)     = RootEnd   (resourceBits; known in DeRez)
end(n)        = start(n) + size(n)
start(c_i)    = start(sequence) + sum_{j<i} size(c_j)
```

Storing `size` only and deriving positions makes the model end-anchored as
well as start-anchored: a node whose end is `RootEnd` (or whose end equals a
known following label) can be solved backwards. That is what the DeRez
symmetry requires.

The parse products and the per-resource evaluation state have different
lifetimes, so they live in different objects. Type definitions are parsed once
and may be instantiated by many resources; the expression arena therefore
belongs to the shared `Program`. This arena holds **both** schema expressions
and resource-body expressions: they are all immutable AST nodes, and one ID
space avoids ambiguity. The resource body compound/case tree is per-resource.

```cpp
struct Program {
    ExprArena exprs;                   // schema and data AST expressions
    FieldArena fields;
    std::vector<FieldId> fieldChildren;
    DataArena data;                    // parsed resource bodies
    std::map<TypeSpec, TypeDefinition> types;
};

struct ResourceInstance {
    const Program* program;
    DataId body;

    // Derived by instantiating this resource:
    SymTable syms;
    LayoutArena nodes;
    std::vector<NodeId> childIds;
    NodeId root;
    SymId rootSize;                    // end(root) = start(root) + rootSize
    SymId rootEnd;                     // known in DeRez; solved in Rez
    std::map<LabelKey, NodeId> labels;
    std::map<ArrayKey, uint32_t> counts;
};
```

A schema expression is a *template*: the same `ExprId` is reused by every
array element and every resource instance. Each concrete occurrence gets its
own `Sym` with a `Computation::EvalExpr { ExprId, ScopeId }`, where the
`ScopeId` refers to the per-instance scope arena (named values, subscript path,
array indices). Data expressions also live in `Program::exprs` but are used by
only one resource. `SymId`, `NodeId` and `ScopeId` must not cross the
`Program`/`ResourceInstance` boundary.

#### 7.9.6 Rough size / "unnecessary part" assessment

- **Essential new code**: expression/`Sym` evaluator with cycle detection
  (~400-700 lines), schema/data instantiation (~300-500), layout/size resolution
  and materialization (~300-500), diagnostics (~100). This replaces
  `ResourceCompiler`/`ResourceDefinitions::compile` and is the actual rewrite.
- **Parser conversion**: mechanical (variant AST, preserve delimiters, add
  `cstring`, keyword/identifier fixes) (~200-400 lines of grammar/AST churn).
- **Data-only DeRez scaffolding**: small (~150-300 lines + CLI + resource
  printing). It needs no symbolic core.
- **Typed DeRez**: the largest *new* body of work (~800-1500 lines depending on
  how much backtracking/equation solving we implement); can grow incrementally.
- **Deferred and mostly independent**: `include`/`read`/`change`/`delete`,
  `$$PackedSize`/`$$Resource`/`$$Format`, date/time variables, full escape
  coverage, `decimal`/`octal` display, `-only`/`-skip`. These are feature work,
  not architecture.

The "unnecessary" part is therefore mostly the deferred feature coverage; the
core rewrite is comparatively small and directly replaces the two-pass engine.

---

## 8. Design decisions / alternatives

### 8.1 Option A: patch the two-pass compiler

Minimal changes:

1. In `IdentifierExpr::evaluateInt`, do not return 0 before lookup. Return 0
   only for labels not yet defined.
2. Never pad/truncate a string using an unresolved/0 length; seed sizes from
   the supplied content length and apply the expression only when resolvable.
3. Add a maximum computed size and diagnostics.
4. Optionally run more than two passes until the produced bytes stabilize.

This would fix issue #250 and most common cases, but:

- forward references in pass 2 still see pass-1 offsets;
- convergence is not guaranteed, and a wrong pass-1 value can still produce
  wrong pass-2 forward offsets;
- all the latent hangs/crashes remain;
- it does not address DeRez at all;
- decomposing the problem into "passes" remains conceptually wrong.

Verdict: useful as a stopgap, not as the target architecture.

### 8.2 Option B: symbolic tree + lazy dependency graph for Rez; separate DeRez decoder

This is the main recommendation. It has the smallest conceptual leap from the
current code (schema/expression ASTs survive) and directly matches the user's
intuition. DeRez shares the schema and expression evaluator but has its own
driver.

### 8.3 Option C: fully unified bidirectional constraint system

Make all relations symmetric constraints and solve in either direction:

- `fieldValue == expr(CountOf, labels, peeks, ...)`
- `size(string) == resolved length`
- `size(concat) == sum(children)`
- `size(repeat) == count * elementSize`

Use a small solver (unification/interval propagation, or a restricted linear
integer solver with backtracking for arrays). This is the most principled and
would handle `$$CountOf` inversion and ambiguous parses uniformly, but it is a
much larger project and risks overengineering.

Recommendation: build B with a well-isolated `EvalContext`, so that the
`CountOf` inversion and DeRez backtracking can grow toward C later without
rewriting the core.

### 8.4 Why not interpret `$$Word` from a materialized buffer only?

Because the same expression may be needed to compute sizes, and sizes may be
needed to compute positions, before the buffer is materialized. Reading from
the symbolic content graph (which can evaluate values on demand) handles both
directions and avoids fixed passes. In practice, peeks are local and
backward-looking, so this is rarely expensive.

### 8.5 Cycles

- Rez: hard cycle in size/value used for size -> error with dependency chain.
- Tautological/self-dependent string length -> fall back to content length.
- DeRez: any unresolved dependency needed to decode -> failure -> `data`.
- Do **not** silently use 0.

### 8.6 Diagnostics

- Every failure should name the field/label/expression and the dependency
  chain (`A depends on B depends on A`).
- Include the source location of the type declaration or resource data item.
- A "resource too large" error is mandatory (it makes hang bugs visible).

### 8.7 Determinism

- Build numeric expressions with the manual's precedence (already correct).
- Array/field iteration order must be source order.
- Evaluate names case-insensitively (current lexer lowercases identifiers).
- Avoid unordered containers in output-affecting paths.

### 8.8 Performance

- Lazy symbol forcing with memoization is O(nodes + edges) for acyclic
  layouts.
- Peek is O(log n) if nodes are indexed by start; otherwise walk the tree
  (fine for resource sizes).
- Backtracking in DeRez should be memoized on `(schema node, bit position)`.

### 8.9 Recommendation

Agreed sequence (2026-10-18):

1. **Step 0 — minimal DeRez scaffolding**: **done** (`Rez/DeRez.cc`,
   `DeRezRoundTrip` CTest). It emits only `data` statements and round-trips
   byte-for-byte. This is independent of the Rez rewrite and gives us a
   golden-test generator and a permanent fallback.
2. **Step 1 — shared symbolic core + Rez port**: keep the parser and schema
   AST (with the changes in §7.6), introduce the symbolic core, and port the
   compiler. Verify against the Apple-generated fixtures (§9.4) and our sample
   corpus.
3. **Step 2 — typed DeRez**: share the schema/expression layer and decoder
   infrastructure; start with the common types (MENU, DITL, WIND, STR#,
   DLOG, SIZE, BNDL, cfrg) and fall back to `data` for everything else.
4. Grow `$$CountOf` equation solving and backtracking incrementally; always
   keep the `data` fallback.

A stopgap patch to the two-pass compiler (defined-label evaluation in pass 1,
no giant padding, size caps) is optional if issue #250 needs a quick fix before
Step 1 lands, but it is not part of the target architecture.

---

## 9. Testing and validation plan

### 9.1 Compile regression tests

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
12. The EVIL example and its `EVI2` variant (§5.6): forward `$$CountOf` in a
    string length, plus a forward label used before the array. The expected
    bytes are recorded in §5.6; current Rez passes EVIL but silently
    miscompiles EVI2, so this is a regression test for the new core.
13. Issue #250 `FONT`, byte-comparing against the Apple-generated golden
    resource (§9.4.1).

Golden fixtures: `Samples/**/*.r` and `LaunchAPPL/Server/*.r` are the
end-to-end corpus. The Apple emulator can generate authoritative fixtures for
any input that uses Apple-compatible syntax (§9.4); store those under a test
fixtures directory. Note that the existing
`build/build-target*/**/*.r.rsrc.bin` files were generated by a previous
build and may differ (byte 2 differs in the resource map in a quick check);
prefer freshly generated fixtures from Apple Rez or from the new implementation
once it is trusted.

### 9.2 DeRez tests

- **Round-trip**: for each fixture resource, `DeRez -> Rez -> compare` must be
  byte-identical.
- **Fallback**: resources whose schema is not reversible must produce a
  `data` statement whose recompilation is byte-identical.
- Corpus: all resources in the built `.APPL`/`.rsrc` outputs, plus the
  standard types in the universal interfaces.
- Specific hard cases: FONT, FOND, MENU, DITL, cfrg, icns, PICT
  (`$$PackedSize`), INTL (long forward-label chains), `flac` (expected
  fallback), and the EVIL example (§5.6) as the target for equation solving.
- **Data-only skeleton**: **implemented**. `Rez/Test/DeRezRoundTrip.cmake`
  (CTest `DeRezRoundTrip`) compiles a fixture, DeRezzes it, recompiles the
  output, DeRezzes again, and compares the texts. The fixture covers numeric
  and high-bit type codes, escaped names, numeric attributes, empty data, and
  negative IDs. Manual checks also round-tripped the built
  `dialog.r.rsrc.bin`, `WDEF`, `wdefshell.r`, `LauncherIcon.r`, and
  `HelloWorld.APPL` resources.

### 9.3 Tooling

- Add a `--dump-ir`/`--trace-expr` debug mode (optional) to inspect symbol
  dependencies.
- Keep the `-d` verbose output useful but never make it part of correctness.
- Add timeouts/bounded memory to the test harness so hangs fail loudly.

### 9.4 Apple Rez/DeRez experiments on the emulator

Access (authorized by Wolfgang):

```sh
ssh virtualtiger
```

- Host: Mac OS X 10.4.11 (Darwin 8.11.0), PowerPC.
- Tools: `/Developer/Tools/Rez`, `/Developer/Tools/DeRez` (Sep 2007).
- Standard RIncludes on this system: `/Developer/Headers/FlatCarbon/`;
  framework versions live under
  `/System/Library/Frameworks/ApplicationServices.framework/.../QD.framework/.../Headers/`.
  `DeRez` needs `-i /Developer/Headers/FlatCarbon` for `#include` files.
- **Write only under `~/RezExperiments/`.** Experiments live in
  `~/RezExperiments/{seps,strings,countof,openarr,labels,menu,font,cycles}/`.
- The SSH connection occasionally times out during banner exchange; retry.

The connection does not use a post-quantum key exchange; OpenSSH prints a
harmless warning on each connection.

#### 9.4.1 Issue #250 (`FONT`)

```sh
# local download, then pipe over ssh
curl -sL https://github.com/user-attachments/files/15524118/test.r.txt \
  | ssh virtualtiger 'cat > ~/RezExperiments/font/test.r'
ssh virtualtiger 'cd ~/RezExperiments/font && \
  /Developer/Tools/Rez -i /Developer/Headers/FlatCarbon -o test.rsrc test.r && \
  /Developer/Tools/DeRez -i /Developer/Headers/FlatCarbon test.rsrc test.r'
```

Results:

- Apple Rez compiles the exact attachment successfully (exit 0).
- The first two bytes are `90 00`, i.e. the flags word is **0x9000**, not
  0xF380. This corrects an earlier assumption: each named boolean in the type
  uses the **first** symbol as value 0. Only the two `boolean = 1` reserved
  bits are 1.
- The bitmap is 288 bytes; both tables have 43 elements; the optional arrays
  are empty. Apple DeRez reproduces the original source (modulo comments).
- This gives us a **golden fixture** for issue #250: our Rez must produce the
  same bytes; our DeRez must at least round-trip them.

#### 9.4.2 Self-referential lengths

```rez
type 'cyc ' {
Start:
    hex string [(End - Start) >> 3];
End:
    hex string;
};
resource 'cyc ' (1) { $"0102 0304", $"0506" };
```

- Apple Rez: exit 0, writes `01 02 03 04 05 06`. The **content length wins**
  over the tautological expression.
- Apple DeRez: `Undefined variable (End) not allowed in expression.` and
  emits `data 'cyc ' (1) { $"0102 0304 0506" };`.
- Same result as the general manual statement: forward labels in expressions
  make DeRez fall back to `data`.

#### 9.4.3 Comma / semicolon semantics (all-constant elements)

Type: `array { integer = 0; }` (no value-consuming fields).

| Data | Element count |
|---|---|
| `{ }` | 0 |
| `{ , }` | 2 |
| `{ ,, }` | 3 |
| `{ ; }` | 1 |
| `{ ;; }` | 2 |
| `{ ;;; }` | 3 |

With value-consuming elements (`array { integer; }`), `{;}` and `{,}` are
rejected because empty elements are not allowed; `{1;2;3}`, `{1,2;3,4}`,
`{1,2,}`, `{1,2;}`, `{1;2;}` are accepted. `{1,2;3,4}` has 4 elements.

Apple DeRez canonical output:

- 0 elements: no delimiter.
- 1 all-constant element: a lone `;`.
- n >= 2 all-constant elements: `n-1` commas.
- Elements with values: commas between elements; computed/constant fields are
  omitted.

So the choice of delimiter is **not** dictated by the type declaration; it is
a property of the data, and DeRez canonicalises it.

#### 9.4.4 Top-level separators

Apple Rez rejects semicolons as top-level resource item separators:
`resource 'F' (2) { 128; x };` is an error, while `{128, x;}` is accepted.
Our own `LaunchAPPLServer.r` uses top-level semicolons, so this is a
deliberate superset we keep.

#### 9.4.5 String length indicators

Type: `hex string[4]; hex string[2]; pstring[4]; pstring[2]; string[4]; wstring[3];`
with short/long data.

- `hex string[4]` pads with zero bytes; `hex string[2]` truncates with
  `Warning: String too large, N bytes truncated.`
- `pstring[4]` pads with NULs; `pstring[2]` truncates with a warning.
- `string[4]` pads; `wstring[3]` truncates with a warning.
- DeRez prints only the logical string; recompiling re-creates the padding.

#### 9.4.6 `$$CountOf` recovery

Single-unknown equations all worked:

| Computed field | Array | DeRez result |
|---|---|---|
| `integer = $$CountOf(A)` | 3 ints | 3 elements |
| `integer = $$CountOf(A) - 1` | 3 ints | 3 elements |
| `integer = $$CountOf(A) * 4 + 10` | 3 ints | 3 elements |
| `integer = $$CountOf(A) / 2` | 6 ints | 6 elements |
| `integer = $$CountOf(A) * $$CountOf(A)` | 3 ints | 3 elements |
| `integer = $$CountOf(A) - $$CountOf(B)` | A=3, B=2 | `data` fallback |

This is consistent with a bounded trial/inversion over a single unknown
count. Two unknowns in one equation are not solved.

#### 9.4.7 Label-difference equations

| Type shape | DeRez result |
|---|---|
| Pre-array `integer = (End - Start)/16; Start: array A {integer;}; End: integer=0;` | `data` fallback |
| Post-array `array A {integer;}; integer = $$CountOf(A)-1; integer=0;` | parsed (3 elements) |
| Post-array `Start2: array A {integer;}; End2: integer=(End2-Start2)/16-1; integer=0;` | parsed (3 elements) |
| Pre-array `integer = $$CountOf(A)-1; array A {pstring;};` | parsed (3 pstrings) |
| Post-array `array A {pstring;}; integer=$$CountOf(A)-1; integer=0;` | parsed (3 pstrings) |

Apple can use post-array information and pre-array `$$CountOf` equations, but
not pre-array general forward-label equations. Our graph-based design will
cover the latter too (decision §10.1.3).

#### 9.4.8 Open-ended arrays

- `MENU` (anonymous array, element min size 5 bytes, followed by `byte = 0`):
  decompiles correctly (2 items).
- Anonymous array + computed constant in a synthetic small type:
  `array { pstring; }; integer = 0;` -> `data` fallback.
  `array { integer; }; integer = 0;` -> `data` fallback.
- Named array + value field: `array A {integer;}; integer;` -> parsed.
- Named array at end, no CountOf: `array A {integer;};` -> parses 2 of 3 and
  prints `Extra bytes follow...`; named `array A {pstring;};` at end -> `data`.
- Anonymous array at end: parses to end.

Conclusion: Apple's heuristics are conservative and not fully consistent.
Implement a correct decoder with backtracking and a `data` fallback; do not
chase exact parity.

#### 9.4.9 `$$ResourceSize`

Not empirically tested, but `Script.r`'s `KSWP` comment states:

- Rez: `$$ResourceSize` is the number of bytes compiled so far; the array-size
  expression is evaluated after the array elements are parsed.
- DeRez: `$$ResourceSize` is the total resource size, known from the start.
- `DeRez` is a preprocessor symbol (0 during Rez, 1 during DeRez).

The `KSWP` type uses this deliberately:
`wide array [$$ResourceSize / 4 - DeRez] { ... }` followed by 4 bytes of fill.

#### 9.4.10 EVIL example

Local `build-host/Rez` results for the examples in §5.6:

- `EVIL` compiles correctly: 17 bytes, string `01 02 03 04 05`, five integers,
  trailing label `0x0028` (40).
- `EVI2` (a pre-array `integer = SomeLabel`) is silently wrong: the pre-array
  field is `0x0010` (16) while the trailing field is `0x0038` (56). Expected:
  both should be 56.

Apple results (emulator):

- `Rez evil.r` fails with `Can't find the array 'A'.` Apple requires A to be
  lexically declared before a `$$CountOf(A)` reference.
- `DeRez` on the equivalent 17-byte resource (generated with a compatible
  temporary type) also reports `Can't find the array 'A'.` and emits a `data`
  statement. It does not solve the equations.
- A control test with the array declared before `$$CountOf(A)` compiles fine,
  including a forward label used in a computed field. So the Apple restriction
  is specifically about `$$CountOf`'s array declaration order, not forward
  labels in general.

Our target behavior: compile both EVIL and EVI2 correctly (forward `$$CountOf`
is structural in Rez), and solve the DeRez equations where possible (the
solver itself is postponed; `data` is the correct fallback until then).

---

## 10. Decisions and remaining open questions

### 10.1 Decisions (from Wolfgang, 2026-10-18)

1. **Scope**: build the shared core plus a minimal DeRez. The *first*
   deliverable is DeRez scaffolding that only decompiles to `data` and is
   round-trip-capable. Typed decompilation comes after.
2. **Compatibility target**: only our own corpus for now (universal RIncludes
   that we use, `Samples/**/*.r`, `LaunchAPPL/Server/*.r`, `libretro/*.r`);
   full language coverage later. Supporting a superset of Rez features is fine
   if it falls out of the architecture.
3. **Exceed Apple where our model naturally allows it** — specifically,
   forward `$$CountOf` references (Apple requires the array to be declared
   first; EVIL in §5.6), pre-array general label-difference equations in DeRez,
   and any Rez cases (like the `EVI2` variant in §5.6) that need more than two
   passes.
4. **Command-line compatibility** with Apple is a non-goal.
5. **Preprocessor**: keep Boost.Wave and accept its differences; do not
   reimplement a case-insensitive C preprocessor by hand.
6. **Parser changes are acceptable** (structured resource bodies preserving
   comma/semicolon semantics, `cstring`, keyword/identifier fixes, a Rez/DeRez
   mode). The parser may stay a **superset** of Apple's syntax.
7. **Normalise our own sample files to Apple syntax** where they rely on the
   superset (notably top-level semicolons -> commas), so the same inputs can be
   fed to Apple Rez/DeRez for differential testing. Rez keeps accepting the
   superset. **Done in `0d1a863613`** ("Normalize sample Rez files to
   Apple-compatible syntax"); all sample `.r` files were then compiled
   successfully with Apple Rez on the emulator.
8. **Testing oracle**: `ssh virtualtiger` reaches a Mac OS X 10.4 emulator with
   Apple's `/Developer/Tools/Rez` and `DeRez`. **Only write under
   `~/RezExperiments/`.** Experiments already performed are in §9.4.
9. **Cycles**: self-referential string lengths are old-template/legacy
   patterns; the list is in §3.2. Apple Rez resolves them by using the supplied
   content length; Apple DeRez emits `data`. Support them in Rez via the
   content-length fallback; `data` is fine for DeRez.
10. **DeRez model**: labels and label differences are dependency-graph nodes;
    begin/end-of-resource labels are implicit; `$$CountOf` equations constrain
    pre- or post-array label differences. See §7.7.1.
11. **Size limit**: default maximum resource size is **16 MB** (the classic
    resource-file limit), with a clear diagnostic and an override for
    experimentation.
12. **Design style**: data-oriented types are **accepted** (the shapes in
    §7.9 were reviewed and approved). The review also shows how much of the
    rewrite is essential vs. deferred feature work.
13. **Unsupported-feature summaries** are in §2.9. All are **confirmed
    deferrable**; none needs to be in the first milestone.
14. **DeRez equation-solving mechanism is postponed**. The intended starting
    point is bounded trial/search (which matches observed Apple behavior);
    the exact solver design can wait until typed DeRez begins.
15. **C++20**: bump the global `CMAKE_CXX_STANDARD` to 20 in a separate commit.
    Done in `c4310bf8b4`. See §7.9.0.

### 10.2 Remaining questions

All previously listed questions are now resolved:

1. **Type-shape review**: confirmed; the data-oriented shapes in §7.9 are
   accepted.
2. **First milestone scope**: confirmed: Step 0 (data-only DeRez scaffolding),
   then the shared core/Rez port, then typed DeRez.
3. **Deferred features**: confirmed; none of §2.9 needs to be in the first
   milestone.

Remaining implementation gaps are listed in §10.3; there are no open product
or architecture questions.

### 10.3 Additional gaps not yet phrased as questions

These are not in §10.2 but should be settled before or during the core work.

**Before starting the core (higher priority)**

1. **Evaluation/error model**: exceptions vs. `Result`/`Expected`; how to
   collect multiple diagnostics and continue; how cycle chains are reported.
   The current notes sketch lazy forcing with exceptions but do not choose.
2. **Final `Computation` shape**: the notes list examples (`Constant`, `Add`,
   `Label`, `CountOf`, `Peek`, ...) but not the complete variant, nor exactly
   how `deps` are recorded (explicitly vs. implicitly by forcing).
3. **Position/anchor API**: finalize the `Position` term type and the
   anchored-peek interface (§7.3.1, §7.7.1). Validate it on EVIL and on
   pre/post-array equations before committing to it.
4. **Parser element grouping**: the exact algorithm for splitting resource-body
   items into array elements using the recorded delimiters, including
   variable-arity elements, nested arrays, and all-constant/empty elements.
   This is a prerequisite for full Rez correctness, not just DeRez.

**Before typed DeRez (not needed for Step 0 or the Rez core)**

6. **Equation-solving interface**: how equations are registered against the
   symbol table, how anchored peeks supply observed values, how candidate
   counts/extents are bounded, and how failure/ambiguity falls back to `data`.
   The mechanism is explicitly postponed (§10.1.14).
7. **Out-of-order assembly**: the decoder may read trailing fields first
   (anchored peek) but must emit the data tree in source order. Define the
   mechanics (deferred nodes, patching, or a two-phase decode).
8. **Preprocessor DeRez mode**: define `rez`/`derez` (case-insensitively, or
   both spellings) and the `#if derez` branch. Needed for `icns` and PICT
   typed decompilation; not needed for data-only DeRez.
9. **Feature dependencies for specific types**: `cstring` (Components/Cmdo),
   comparisons `<`/`>=` and `$$PackedSize` (PICT), `$$ResourceSize` (KSWP).
   These are deferred, but they cap typed DeRez coverage.
10. **Nested-array keys**: finalize `ArrayKey`/`LabelKey` (name + subscript
    path) and the `$$CountOf`/`$$ArrayIndex` context rules for nested arrays
    (FOND is the stress case).
11. **Open-ended array policy**: define the backtracking bounds, ambiguity
    handling, and when to give up in favor of `data`.

**Process / verification**

12. **Sample-file normalisation** to Apple syntax is **done** in
    `0d1a863613`: only top-level item separators in
    `LaunchAPPL/Server/LaunchAPPLServer.r` and `Samples/WDEF/wdefshell.r`
    needed changing (semicolons -> commas); array-element semicolons are
    Apple-compatible and were left alone. Our Rez produces byte-identical
    output before/after, and Apple Rez compiles all sample `.r` files.
13. **Issue #250 stopgap**: decide whether to patch the current two-pass Rez
    before the rewrite lands, or leave the issue open until the new core.
14. **Untested Apple behavior**: `$$ResourceSize` semantics are from the
    `Script.r` comment only; `$$PackedSize`, `$$Resource`, `$$Format`, and
    `include`/`read`/`change`/`delete` have not been exercised on the emulator.
15. **Typed-DeRez validation**: Apple behavior is characterised only on
    synthetic cases and FONT/MENU; FOND, cfrg, icns, PICT, and the
    pre-array-label-difference improvement are unvalidated by an
    implementation.

---

## 11. File / symbol index

Current implementation:

- `Rez/RezParser.yy` — grammar; `type_definition` L182, `simple_field_definition`
  L220, `array_definition` L277, `switch_definition` L311, `value` L337,
  `resource` L430, `res_spec` L439, `resource_body` L487, `data` L503.
- `Rez/RezLexer.cc` — Boost.Wave setup, prefilter, macros (L93-124).
- `Rez/RezLexerNextToken.cc` — keyword table (L171-218), number/string
  conversions (L11-135).
- `Rez/RezWorld.h/.cc` — schema registry and resource compilation entry points.
- `Rez/ResourceDefinitions.h/.cc` — schema AST and per-field compilation.
- `Rez/Expression.h/.cc` — expression AST and evaluation.
- `Rez/ResourceCompiler.h/.cc` — two-pass compiler, bit buffer, labels,
  array counts.
- `Rez/ResSpec.h` — type/id/name/attrs.
- `Rez/Rez.cc` — CLI and resource-file I/O.
- `Rez/DeRez.cc` — Step 0 DeRez: data-only decompiler and round-trip output.
- `ResourceFiles/*` — resource file reader/writer.
- `Rez/Test/UnitTests.cc` — lexer + `BinaryOutput` tests.
- `Rez/Test/DeRezRoundTrip.r`, `Rez/Test/DeRezRoundTrip.cmake` — data-only
  round-trip fixture and CTest.

Reference material:

- `/home/wolfgang/Projects/LegacyDocs/Rez Documentation/DeRez and Rez`
  (extract with `tr '\r' '\n' | strings`).
- `build/toolchain/universal/RIncludes/*.r` — schemas.
- `Samples/**/*.r`, `LaunchAPPL/Server/*.r`, `libretro/*.r` — data/schemas.
- GitHub issue #250 and its attachment
  `https://github.com/user-attachments/files/15524118/test.r.txt`.

---

## 12. Glossary

- **Schema / type definition**: the parsed `type ...` template.
- **Resource body / data tree**: the values supplied in `resource ... { }`.
- **Layout**: the ordered, sized tree of fields/elements representing the
  output bit stream.
- **Label**: a named bit offset in a type declaration; indexed inside arrays.
- **Peek**: reading bits from the resource at a label (`$$Word` etc.).
- **CountOf / ArrayIndex**: structural array metadata exposed to expressions.
- **Rez direction**: data tree -> bits. **DeRez direction**: bits -> data tree.
- **Pass**: one full traversal/write of the resource in the current
  implementation; the new design replaces passes with lazy dependency
  resolution.

---

## 13. Step 1 implementation plan (2026-10-19)

Step 1 delivers the shared symbolic core and ports Rez to it. Typed DeRez and
equation solving remain out of scope. The guiding invariant is: one instance
tree; positions are derived from anchors (`RootStart`, `RootEnd`), never stored;
every unknown is a `Sym` with a data-defined `Computation`; no fixed pass count.

The sub-steps below are intended to map roughly one-to-one onto commits. The new
pipeline is kept behind a switch until the corpus matches, so intermediate
commits stay green.

1. **Core primitives.** `Id<Tag>`, `Arena`, `Range`, source locations.
   No behavior change. Validation: unit tests for typed IDs and ranges.
   Commit: "Add typed ID/arena core".
2. **Values, expressions, symbols.** `Value`, flat `Expr` arena and a `switch`
   evaluator, `Sym`/`SymState`, the data-driven `Computation` variant,
   `force()` with a dependency stack and cycle reporting. Settle the
   eval/error model (§10.3.1-2) here. Validation: hand-built expression and
   cycle tests. Commit: "Add symbolic evaluator".
3. **New schema AST.** Flat `Field` variant plus `FieldRange`; the parser emits
   it. Fold in only the parser prerequisites the corpus needs (`cstring`,
   operators, keywords as identifiers). Validation: parser/AST dump tests.
   Commit: "Move schema AST to flat arenas".
4. **Resource data tree and element grouping.** `DataItem`/`CompoundData`/
   `CaseData` preserving separators; group items into array elements including
   `{,}`, `{;}`, all-constant and variable-arity elements. Validation: the
   separator cases from §9.4.3. Commit: "Preserve resource-body structure".
5. **Layout tree and anchors.** `Node` with only `size`; `Position`/`Anchor`
   terms; `startOf()`/`sizeOf()`; `RootStart`/`RootEnd`. Validate the shape on
   FONT, EVIL and EVI2 before proceeding. Commit: "Add anchored layout tree".
6. **Rez instantiation.** Schema x data -> layout: `Concat`, `Repeat`, `Switch`,
   labels, align/fill, forward `$$CountOf`, nested array indices. Validation:
   instantiation tests, EVIL structurally. Commit: "Instantiate resources into
   layout tree".
7. **Materialization and new Rez driver.** Force sizes, bit writer, symbolic
   peek provider, 16 MB and zero-width guards. New pipeline behind a flag or
   environment switch. Validation: differential corpus, old vs. new output
   byte-identical; issue #250 and EVI2 correct. Commit: "Add symbolic Rez
   backend".
8. **Flip default and delete the old engine.** Remove `ResourceCompiler`, the
   old `ResourceDefinitions::compile`, and the old expression hierarchy; keep
   the regression tests. Validation: full `Rez`/`DeRez` suite plus corpus.
   Commit: "Use symbolic core as the Rez compiler".

Explicitly deferred: typed DeRez, `$$CountOf` equation solving,
`include`/`read`/`change`/`delete`, `$$PackedSize`/`$$Resource`/`$$Format`, and
full language coverage.

### 13.1 Step 1 implementation status (2026-10-19)

Step 1 is implemented. The new compiler is the only Rez backend; the legacy
two-pass compiler (`ResourceCompiler`, the `compile()` methods on the schema
nodes, and the expression evaluators) has been removed.

New core files:

- `Rez/Core/Id.h` -- tagged IDs, append-only arenas.
- `Rez/Core/Value.h` -- `Value`, flat expression arena, `EvalError`.
- `Rez/Core/Model.h` -- schema/data arenas, `Program`/`TypeDefinition`/
  `FieldRange`, `Sym`/`Computation`, layout `Node`, `ResourceInstance`.
- `Rez/Core/Compile.{h,cc}` -- instantiation, the lazy evaluator,
  position/size derivation, and emission.
- `Rez/TypeSpec.h` -- the type-definition lookup key.

What is covered:

- The parser emits `ExprId`, `FieldId` and `DataId` directly; the old
  polymorphic AST and the conversion layer are gone. Type definitions and
  expression ASTs live in the shared `Program`; `Sym`/`Scope`/`Node` and the
  per-resource `childIds` live in `ResourceInstance`.
- Every unknown is a `Sym` with a data-defined `Computation`; forcing is lazy
  and cycle-checked.
- Layout nodes store only `size`; `start` is a memoized `CStart` term computed
  as `start(parent) + prefix sum of earlier siblings`.
- Forward `$$CountOf` (EVIL) and forward label references (EVI2) resolve
  correctly and consistently. The same label can no longer take two values in
  one resource.
- All-constant array elements take their count from the separators
  (`{}`/`{,}`/`{;}`/`{;;}`), and the parser preserves comma/semicolon order.
- Self-referential string lengths (the ppat idiom) detect the cycle and fall
  back to the supplied content length, matching Apple Rez.
- The 16 MB resource-size limit and zero-width writes are guarded.

Validation:

- `RezUnitTests`, `DeRezRoundTrip`, `Issue250` and `SymbolicRegressions` pass.
  `Issue250` checks the FONT fixture from issue #250: the symbolic core
  computes `Offset = 192`, while the old compiler produced 48.
- Before deleting the legacy engine, `Samples/Dialog`, `Samples/SharedLibrary`,
  `Samples/WDEF/wdefshell`, `LaunchAPPL/Server/LaunchAPPLServer` and
  `LaunchAPPL/Server/LauncherIcon` were compiled with both backends and the
  resource forks compared byte-for-byte; all matched. `Samples/WDEF/wdef` and
  `Samples/SystemExtension` were also checked by hand against the legacy
  output.
- After installing the new binaries into `build/toolchain`, the
  `Retro68APPL.r` application template was compiled with `--copy`/`--data`
  exactly as `add_application` does. Its resource fork is byte-identical to the
  existing HelloWorld application resource fork (verified through DeRez).

Decisions taken while implementing (formerly §10.3 gaps):

- **Error model**: evaluation uses exceptions (`EvalError`, and `CycleError`
  carrying the offending symbol chain). Structural failures abort the current
  resource; diagnostics go through the existing sink. Array-count mismatches
  are reported and compilation continues. Cycles reset the symbols they touch
  to `Unknown` so a local fallback (self-referential string lengths) can
  retry.
- **`Computation` shape**: the variant contains `CConstant`, `CEvalExpr`,
  `CBinary`, `CUnary`, `CStart`, `CPeek`, `CSum`, `CFillSize`,
  `CAlignSize`, `CStringSize`. Label and `$$CountOf` references are resolved
  by `evalExpr()` with the current `Scope`; they do not need separate symbols.
- **Position API**: `Node` stores only `size` and a memoized `start` symbol;
  `CStart` computes `start(parent) + prefix sum` and the root is anchored at
  zero. This was validated on FONT, EVIL and EVI2.
- **Element grouping**: consecutive values fill one element until its
  value-consuming slots are satisfied; commas and semicolons then delimit
  elements. Zero-slot (all-constant) elements count delimiters directly. The
  documented `{}`/`{,}`/`{;}`/`{;;}` cases pass.

Deviation from the written sub-step ordering: none remains. The earlier
conversion adapter was removed once the parser was switched to emit the core
arenas directly. The arena shapes were corrected during that switch (§7.9.1.1,
§7.9.3, §7.9.5): direct children live in an ID-list arena, and parsed schema
and data expressions share the `Program` expression arena.

Known limitations carried forward into Step 2:

- DeRez is still data-only; typed decompilation and equation solving are the
  next milestone.
- The parser does not yet understand `cstring`, the comparison/logical
  operators, `%`, or the full escape set; none is needed by the current
  corpus. The core already models `CString`.
- `$$ArrayIndex` ignores an explicit subscript argument (not used by the
  corpus); `$$CountOf` accepts subscripts.
- Resource IDs/names are still evaluated at parse time.
- Diagnostics from included files report the main file name with the included
  file's line number, because the lexer's `curFile` string is overwritten for
  each token while locations keep a pointer to it. This is a pre-existing
  diagnostic bug, not a compiler bug.
