# Rez language notes

Date: 2026-10-18
Author: Zed (research notes for Wolfgang)
Status: language and corpus research.

Companion documents:

- [Rez / DeRez / Rizz architecture](2026-10-19-rez-derez-architecture.md)
- [Rez / DeRez / Rizz implementation plan](2026-10-19-rez-derez-implementation-plan.md)

This document is the general introduction to Rez and preserves the research
findings from the original combined notes. It deliberately does not prescribe
the target architecture or the implementation sequence; those live in the
companion documents.

## Purpose and confidence

Scope of the research:

- the `Rez` implementation in `Rez/`,
- the Rez language as documented by Apple: the DocViewer "DeRez and Rez"
  manual and Appendix E ("Resource Compiler and Decompiler") of *A/UX Toolbox:
  Macintosh ROM Interface* (1990),
- the type/data corpus under `build/toolchain/universal/RIncludes`,
  `Samples/*/*.r`, `LaunchAPPL/Server/*.r`, and `libretro/*.r`,
- GitHub issue [autc04/Retro68#250](https://github.com/autc04/Retro68/issues/250)
  ("Rez gets stuck compiling FONT").

Confidence note: statements about the implementation were verified by reading
the code and running the host `Rez` binary. Statements about Apple's original
Rez/DeRez internals are inferred from the manuals or from observed behavior of
the universal RIncludes. Apple behavior marked as observed was tested on the
Mac OS X 10.4 emulator described below. Appendix E was cross-checked against
that emulator; places where it and the implementation disagree are called out
explicitly.

## Key conclusions

- Rez is not a conventional byte serializer. It is a **bit-level,
  data-dependent serialization language**. Field, string, and array sizes may
  depend on values read from the resource itself (`$$Word`, `$$Long`,
  `$$BitField`, `$$PackedSize`), on labels (bit offsets), and on `$$CountOf` /
  `$$ArrayIndex`.
- The schema is used in both directions: Rez turns a data tree into bits;
  DeRez turns bits into a data tree. The hard DeRez problems are the inverse of
  the Rez mechanisms: recovering `$$CountOf` relations, choosing switch cases
  via `key`, and resolving open-ended arrays.
- The previous implementation was a fixed two-pass streaming compiler. It had
  no dependency tracking, no fixed-point iteration, no cycle detection, and no
  sanity bound on computed sizes. Issue #250 is a direct consequence.
- A symbolic layout with lazy, memoized evaluation and explicit dependencies
  explains both directions. Unknown values must never be coerced to zero.
- Apple's DeRez is conservative. It uses pre-array `$$CountOf` equations and
  post-array information, but it refuses pre-array general forward-label
  equations and often falls back to `data`. Falling back to `data` is always a
  correct DeRez result.
- The real-world corpus exercises many features that a minimal implementation
  does not need: `#if derez`, `cstring`, `$$PackedSize`, nested switches,
  subscripts on `$$CountOf`, self-referential lengths, and open-ended arrays.
- Numeric expressions are uniformly **32-bit signed**. There is no unsigned
  arithmetic and no integer wider than 32 bits; `unsigned` and the radix
  prefixes are DeRez display hints. `4294967295` and `-1` denote the same
  value, and `bitstring[n]` is limited to `1 <= n <= 32` (no `bitstring[33]`).
  Field assignment range-checks; it does not silently truncate.

## How to think about the problem

The useful reframing is: Rez is a **schema instantiation and constraint problem
over a bit stream**, not a conventional two-pass assembler.

Given a schema `S` and a direction:

- **Rez**: input is a data tree `D`; output is a bit string `B`. Structure is
  determined by `D`. Unknowns are sizes, label offsets, and computed values.
- **DeRez**: input is a bit string `B`; output is a data tree `D`. Some
  structure is determined by `B` (switch keys, string lengths, counts encoded
  in fields); the unknowns are cuts and choices.

Both directions need:

1. symbolic integers and positions, with "unknown" distinct from zero;
2. a tree of regions with symbolic start/size, preserving element boundaries;
3. lazy, memoized evaluation with dependency tracking and cycle detection;
4. content access at a bit position (peek);
5. structural array counts and indices;
6. deterministic diagnostics and hard bounds;
7. round-trip validation for DeRez, with a `data` fallback;
8. positions derived from sizes and anchors, rather than stored as independent
   state.

The last point is what replaces the notion of "passes": sizes are primary,
positions are prefix sums anchored at the beginning or end of a scope, and a
dependency graph resolves values when needed.

## The Rez language

Primary references:

- `/home/wolfgang/Projects/LegacyDocs/Rez Documentation/DeRez and Rez`
  (Apple DocViewer, 1994/1995). It is largely readable as MacRoman/ISO-8859
  text after `tr '\r' '\n' | strings`.
- Appendix E, "Resource Compiler and Decompiler", in *A/UX Toolbox: Macintosh
  ROM Interface* (030-0787-A, 1990). This is an older description of the same
  language and is the source for the exact numeric ranges, the canonical escape
  table, and several syntax details below.

The most relevant sections are:

- "Structure of a resource description file"
- "Resource description statements" (include/read/data/type/delete/change/resource)
- "Data-type specifications", "Fill and align types", "Array type", "Switch type"
- "Symbol definitions"
- "Labels", "Built-in functions to access resource data", "Declaring labels within arrays", "Label limitations"
- "Preprocessor directives"
- "Resource description syntax" (numbers, expressions, variables/functions, strings, escapes)
- "Rez--resource compiler", "DeRez--Resource decompiler"

### Execution model: a bit stream, not bytes

- The resource is a **stream of bits**. Integers and strings may start at any
  bit position. `fill bit`, `bitstring[n]`, and `align nibble/byte/word/long`
  make this explicit.
- Values are written MSB-first. `peek(bitPos, size)` reads arbitrary bit
  ranges.
- Label positions are **relative to the start of the resource** and measured
  in bits.
- Numeric arithmetic is 32-bit signed. Arithmetic results wrap modulo 2^32;
  assigning a value to a field does **not** silently truncate: the value must
  fit the field's range or Rez reports an error (Appendix E, confirmed on the
  emulator). `unsigned` only affects DeRez display; Rez ignores it (manual
  p. 15).
- Literals (`'ABCD'`) are numbers; strings (`"ABCD"`) are byte strings. Short
  literals are zero-extended on the high side (`'A' == 65`, `'AB' == 0x4142`).

### Numeric expression type system

Appendix E and the emulator experiments agree on a simple model: **every numeric
expression is a 32-bit signed two's-complement integer**. There is no unsigned
arithmetic mode, no wider integer type, and no distinction between a "signed"
and an "unsigned" expression value.

- Constants are 32-bit bit patterns. Decimal constants may be written
  `0 .. 4294967295`; hex may be written `0x0 .. 0xFFFFFFFF` (`$...` likewise).
  Anything larger is rejected as `Invalid number` (observed).
- A leading `-` is a unary operator, not part of the literal. It negates the
  already-wrapped 32-bit magnitude. Consequently `-1` and `4294967295` are the
  *same value*, and `-2147483649` evaluates to `+2147483647` rather than
  producing an error (`-4294967295` evaluates to `1`). Appendix E's range
  `4294967295 .. -2147483648` describes the useful extremes, not a lexer rule.
- Arithmetic wraps modulo 2^32: `2147483647 + 1 == 0x80000000`,
  `4294967295 * 2 == -2`, `65536 * 65536 == 0`.
- Division and remainder truncate toward zero (C / 68k semantics):
  `-7 / 2 == -3`, `-7 % 2 == -1`, `7 / -2 == -3`, `7 % -2 == 1`.
  Division or remainder by zero is a compile-time `Divide by zero` error.
- `>>` is an **arithmetic** right shift: `-1 >> 1 == -1`, `-8 >> 2 == -2`,
  and `-1 >> 32 == -1` (the sign fills for counts >= 32). `<<` shifts in
  zeroes; `1 << 32 == 0`. A negative shift count yields 0 (`1 << -1 == 0`).
- Comparisons are **signed**: `4294967295 > 0` is 0 and `4294967295 < 0` is 1.
  `==` therefore reports `4294967295 == -1` as true. `!`, `&&`, `||` and all
  comparisons produce `1` or `0`.
- Literals (`'A'`) are numbers, zero-extended on the left to 32 bits; string
  values (`"A"`) are a separate type and cannot be used in arithmetic. A
  `char` field takes a string, not a literal: `char = 'A'` is rejected, while
  `char = "A"` works.
- **Field storage** applies a width check, not a type conversion. For an n-bit
  numeric field the accepted range is
  `-(2^(n-1)) <= value <= 2^n - 1`; outside that range Rez reports
  `The value ... is too big to fit in n bits`. This asymmetric range is why
  both spellings of a bit pattern are accepted: `byte` takes `-128 .. 255`,
  `integer` takes `-32768 .. 65535`, `longint` takes
  `-2147483648 .. 4294967295`. `byte = -1` and `byte = 255` both write `0xFF`;
  `byte = 4294967295` is accepted because the expression has already wrapped to
  `-1`, while `byte = 256` is rejected.
- `unsigned` is **only a DeRez display attribute**. It does not affect Rez's
  parsing, arithmetic, range check, or stored bits: `unsigned byte = -1` is
  accepted and writes `0xFF`; `boolean = -1` is accepted and sets the bit.
- `bitstring[n]` is a numeric field of n bits, `1 <= n <= 32` (checked even when
  n is a computed expression). `bitstring[8]`/`byte`, `bitstring[16]`/`integer`,
  `bitstring[32]`/`longint` are the same storage. There is **no
  `bitstring[33]`**; the error is
  `Bitstring size out of range (33) should be 1<=n<=32`.
- DeRez treats numeric fields as **signed by default**, sign-extending from the
  field's most significant stored bit. This applies to `bitstring[n]` and
  `byte`/`integer` too: a `bitstring[31]` holding 31 one bits is printed as
  `-1`, and `byte 0xFF` as `-1`, unless the declaration has `unsigned` (then
  `0x7FFFFFFF` / `0xFF`). This is a DeRez decode/display property; the stored
  bits are unaffected.
- Peek functions return a signed value sign-extended from the requested width:
  `$$BitField(label, 0, 1)` over a set bit returns `-1`; `$$Byte` over `0xFF`
  returns `-1`; `$$Word` over `0xFFFF` returns `-1`. Mask the result when an
  unsigned value is wanted.
- The operator set and precedence are in Appendix E, Table E-2: parentheses,
  unary `-`/`~`/`!`, `* / %`, `+ -`, `<< >>`, relational, equality, `&`, `^`,
  `|`, `&&`, `||`, all left-associative at equal precedence. (The OCR of the
  table shows the complement operator as a second `-`; it is `~`.)

Worked examples (Apple Rez, observed):

| Expression | Stored / returned value |
|---|---|
| `4294967295` | `0xFFFFFFFF` (`-1`) |
| `-1` | `0xFFFFFFFF` (`-1`) |
| `4294967295 / 2` | `0` |
| `-1 / 2` | `0` |
| `4294967295 == -1` | `1` |
| `4294967295 > 0` | `0` |
| `1 << 32` | `0` |
| `-1 >> 32` | `-1` |
| `bitstring[1] = -1` | one set bit; signed DeRez shows `-1` |
| `byte = 4294967295` | `0xFF` |

### Top-level statements

| Statement | Meaning | Implementation status at time of research |
|---|---|---|
| `type ...` | Declare a schema for a type (or type+ID) | implemented |
| `resource ...` | Compile data using the latest matching schema | implemented |
| `data ...` | Raw string/hex data as a resource | implemented |
| `read ...` | Read a file's data fork as a resource | not implemented (token only) |
| `include ...` | Copy resources from another resource file | not implemented (token only) |
| `change ...` / `delete ...` | Alter an existing output file | not implemented (token only) |

The preprocessor (`#include`, `#define`, `#undef`, `#if/#elif/#else/#endif`,
`#printf`) runs before the Rez grammar (Boost.Wave). Predefined macros are
`true=1`, `false=0`, and `rez`/`derez` (1/0 while Rez is running, 0/1 while
DeRez is running). Rez identifiers are matched case-insensitively but keep
their spelling: DeRez prints named values and case tags as they appear in the
type definition. `#if`/`#elif` also accept
`defined name` and `defined(name)`. `#printf` writes to standard error and has
no trailing semicolon.

### Type schemas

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

- `type-name [= expr]` / `[n] [= expr]`: **anonymous default/constant**. The
  field value is fixed by the schema. It consumes no input value. Compilation
  writes `expr`; DeRez omits it from the data body.
- `type-name IDENT [= value]`: a **symbolic value of the field**. The field
  still needs a value; writing `IDENT` in the data body means "write that
  number". Consecutive names without explicit values get 0, 1, 2, ... starting
  at 0 for the first name of that field.
- Named values are visible only while evaluating that field's own value (and
  its enclosing field's value expressions).
- `key` marks the constant field used to select a `switch` case when
  decompiling. The previous Rez parsed it but ignored it.
- `hex`, `literal`, `binary`, `decimal`, `octal`, `unsigned` are display
  attributes for DeRez. Rez ignores them, except that they affect parsing of
  the declaration. The parser at the time of research supported `hex`, `key`,
  `unsigned`, `literal`, and `binary`; not `decimal` or `octal`.
- The full numeric declaration form is
  `[unsigned] [radix] numeric-type [= expr | symbol-definition...]`, where
  `radix` is `hex`, `decimal`, `octal`, `binary`, or `literal`.
- A later `type` declaration for the same type/ID range overrides an earlier
  one; the last declaration read before a `resource` is the one used. The
  variant `type 'X' [(id-range)] as 'Y';` aliases an existing schema.

Data types:

| Type | Size / semantics |
|---|---|
| `boolean` | 1 bit; declared as `unsigned bitstring[1]`, but `unsigned` does not constrain Rez (`boolean = -1` is accepted and sets the bit); `true`/`false` are predefined macros |
| `bitstring[n]` | n bits, **`1 <= n <= 32`** (n is an expression, checked at evaluation; `bitstring[33]` is an error) |
| `byte` | 8 bits; `bitstring[8]`; range `-128..255` |
| `integer` / `int` | 16 bits; `bitstring[16]`; range `-32768..65535` |
| `longint` | 32 bits; `bitstring[32]`; range `-2147483648..4294967295` |
| `char` | 8 bits; value is a 1-char string or a symbolic string; numeric literals are rejected; `char` == `string[1]` |
| `string[n]` | n **bytes**, no length header, `1 <= n <= 2147483647`; `char` == `string[1]` |
| `pstring[n]` | n **characters**, `1 <= n <= 255`; total n+1 bytes; over-long data is truncated with a warning |
| `wstring[n]` | n characters, `1 <= n <= 65535`; total n+2 bytes; over-long data is truncated with a warning |
| `cstring[n]` | n bytes total; the content is truncated to n bytes. A NUL terminator is appended only if the content is shorter than n; if it fills the field exactly, the terminator is missing (Rez warns). Embedded NULs are stored but confuse DeRez/C |
| `hex string[n]` | n bytes; DeRez prints as `$"..."` |
| `point` | 2 x 16-bit signed integers: `{v, h}` |
| `rect` | 4 x 16-bit signed integers: `{top, left, bottom, right}` |

String length behavior (manual p. 16): with a length indicator, data is
truncated or right-padded with NULs. Without one, `pstring`/`wstring`/`cstring`
derive the length from the supplied content; a plain `string` without `[n]`
takes the supplied content's length. In DeRez, a plain `string`/`hex string`
without a length has no independent size: its extent is the layout's, bounded
by its start and by the next sibling's start (or the enclosing sequence's end),
so it is decodable once those boundaries are known.

Length expressions are range-checked by type: `1..2147483647` for `string` and
`cstring`, `1..255` for `pstring`, `1..65535` for `wstring` (observed errors:
`String out of range (0) should be 1<=n<=2147483647`, and analogous messages).
Padding is always NUL; over-long data is truncated with a warning. A literal
cannot be assigned to a string type (`string[3] = 65` is rejected with
`Expected string, but got number`).

The declared width is the **content area**, and a `pstring`/`wstring` prefix
holds the **logical** length, not the padded area. Observed with Apple Rez:

| Declaration / body | Bytes |
|---|---|
| `pstring[5]` `"abc"` | `03 61 62 63 00 00` |
| `pstring` `"abc"` | `03 61 62 63` |
| `pstring[2]` `"abc"` | `02 61 62` (1 character truncated) |
| `pstring[5]` `""` | `00 00 00 00 00 00` |
| `wstring[5]` `"abc"` | `00 03 61 62 63 00 00` |
| `cstring[5]` `"abc"` | `61 62 63 00 00` |
| `cstring[2]` `"abc"` | `61 62` (1 character truncated; no terminator) |
| `cstring[2]` `"ab"` | `61 62` (terminator missing) |
| `cstring[3]` `"ab"` | `61 62 00` |
| `string[2]` `"abc"` | `61 62` (1 byte truncated) |

Truncation warnings: `Pascal string too large, N characters truncated.`,
`Word string too large, N characters truncated.`, `String too large, N bytes
truncated.`, `C string too large, N characters truncated.`; a `cstring` that
fills its field exactly warns `the terminating '\0' byte will be missing`.

Apple's DeRez clamps a `pstring`/`wstring` value to `min(prefix, declared)` and
reports bytes beyond the declared area as trailing data (probed with a prefix
larger than the declared width).

DeRez cstring decoding (probed 2026-10-26):

- A **declared width is the whole content area**. DeRez reads all n bytes and
  strips *trailing* NULs; embedded NULs are content and print as `\0x00`.
  `cstring[5]` over `61 00 62 00 00` prints `"a\0x00b"`, over `61 00 00 00 00`
  prints `"a"`, over five NULs prints `""`.
- Without a declared width the field **ends at its first NUL**. `cstring;` over
  `61 62 00` prints `"ab"`. With a following field, `cstring; integer;` over
  `61 62 00 34 12` prints `"ab", 13330`.
- Without a declared width and **without any NUL**, a following field makes
  Apple fall back to `data` (`cstring; integer;` over `61 62 63 34 12`). As the
  last field Apple prints `"abcd"` for five bytes (`61 62 63 64 65`), i.e. it
  drops the final byte; we treat a missing terminator as an error and fall back
  to `data` instead.

Strings and escapes (Appendix E):

- Adjacent strings concatenate when separated only by whitespace (newlines and
  comments count as whitespace). A pair of adjacent quotes (`""`) is ignored,
  which is how a string continues across lines: `"Hello ""out "` is
  `"Hello out "`.
- Escapes: `\t`, `\b`, `\r`, `\n`, `\f`, `\v`, `\?` (rubout), `\\`, `\'`,
  `\"`. Numeric escapes: `\0Bbbbbbbbb` (binary, 8 digits), `\ooo` (octal,
  exactly 3 digits), `\0Dddd` (decimal, 3 digits), `\0xhh` and `\$hh` (hex,
  2 digits).
- **`\n` is a Macintosh RETURN (`$0D`), not LINE FEED.** A/UX itself maps `\n`
  to `$0A`, but Rez always follows the Macintosh convention (Appendix E). The
  historical Linux implementation treated `\n` as a newline.
- Octal escapes are exactly three digits: write `AB\007CD`, not `AB\7CD`.

`fill` and `align`:

- `fill bit|nibble|byte|word|long [n]` writes zero bits; the size is
  `unit * n`. `fill long` == `fill word[2]` == `fill bit[32]`.
- `align bit|nibble|byte|word|long` pads **once, at its position**, with zero
  bits until the current position is aligned. Appendix E also says the
  alignment "affects all data from the point where it is specified until the
  next align statement", but Apple Rez 2007 does not align later fields
  automatically: `byte; align word; byte; byte; byte;` produced
  `11 00 22 33 44`. Treat `align` as a one-shot pad.

### Arrays

Forms:

```rez
array Name { ... };          // named, used by $$CountOf
array [expr] { ... };        // fixed element count
array { ... };               // anonymous/open-ended
wide array ...               // wide is a DeRez formatting hint
```

- In a resource body, the data for an array field is a braced group, **in
  addition to** the braces of the `resource` statement:

  ```rez
  type 'T1' { array [3] { integer; }; };
  resource 'T1' (1) { { 10, 20, 30 } };

  type 'T2' { integer = 0; array [2] { byte; byte; }; };
  resource 'T2' (1) { { 0x11, 0x22, 0x33, 0x44 } };
  ```

  Inside the array group the values are a flat list; a nested array adds
  another brace level per element. Appendix E's `'STR#'` example writes
  `resource 'STR#' (280) { "this", "is", "a", "test" };` without the inner
  brace group; Apple Rez 2007 rejects that form with
  `Expected '{', but got string of size ...`. Use the braced form.

Semantics:

- The element list is repeated **zero or more times**. In Rez, the number of
  elements is determined by the data supplied in the resource body.
  `[expr]` is a consistency constraint ("must be exactly expr elements").
- An array named `A` is intended to be referenced by a `$$CountOf(A)` in an
  earlier field. In Rez, `$$CountOf(A)` is the number of elements supplied.
  In DeRez, a preceding `$$CountOf(A)` lets DeRez know the count: the count is
  recovered from the decoded value of that field.
- `wide` only changes DeRez's line breaking.
- **Element separators are semantically significant.** In a resource body,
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
  element** (`{;}`); `{,}` would mean two elements and `{}` zero. This
  distinction is in the data, not in the type: a type declaration only uses
  `;` to terminate field declarations. DeRez does not mirror the input's
  separator style; it canonicalises to commas between elements and emits a
  lone `;` for a single all-constant element (observed on Apple DeRez).

  The manual's `xyzy` example relies on this:

  ```rez
  type 'xyzy' { array Increment { integer = $$ArrayIndex(Increment); }; };
  resource 'xyzy' (0) { { } };    // 0 elements
  resource 'xyzy' (1) { { , } };  // 2 elements
  resource 'xyzy' (3) { { ;; } }; // 2 elements
  resource 'xyzy' (4) { { ; } };  // 1 element
  ```

  The historical parser flattened commas and semicolons into a single item
  list, so this distinction and the empty-element cases were lost.

- Nested arrays add subscripts. Labels inside arrays are indexed 1..n, with
  one subscript per nesting level, rightmost varying fastest
  (`foo[1,2]`, `foo[2,1]`, ...).
- `$$ArrayIndex(A)` returns the current 1-based index of array `A`.
- `$$CountOf(A[sub...])` exists in the corpus (e.g. `Quickdraw.r:393`); the
  historical parser asserted that it had no arguments.

### Switch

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
- The historical compiler selected by tag and ignored the key entirely.

### Labels and built-in functions

A label is `name:` placed between fields; its value is the **bit offset from
the start of the resource** of the position where it occurs.

- Labels are local to a type declaration.
- More than one label may be placed at the same position.
- Labels may be referenced from expressions, including forward references.
- In arrays, labels are indexed by the array subscripts.
- For the peek functions (`$$Byte/$$Word/$$Long/$$BitField`) the manual
  requires the label to occur **lexically before** the expression.

Built-ins:

| Function | Meaning | Status at time of research |
|---|---|---|
| `$$CountOf(A)` | number of elements of array A | implemented (no subscripts) |
| `$$ArrayIndex(A)` | current 1-based index in array A | implemented |
| `$$Word(label)` | 16 bits at label | implemented |
| `$$Byte(label)` | 8 bits at label | implemented |
| `$$Long(label)` | 32 bits at label | implemented |
| `$$BitField(label, start, n)` | n bits at label+start (documented `n <= 32`; Apple Rez 2007 returns 0 for `n` outside 1..32 instead of diagnosing) | implemented |
| `$$Read("file")` | file content as a string | implemented |
| `$$Resource(file, 'type', id)` | resource contents as a string | not implemented |
| `$$ResourceSize` | bytes compiled so far (Rez) / total size (DeRez) | not implemented |
| `$$PackedSize(start, rowBytes, rowCount)` | PackBits unpacked size | not implemented |
| `$$Date`, `$$Time`, `$$Day`, `$$Hour`, ... | environment values | not implemented |
| `$$Format(...)` | printf-like string | not implemented |
| `$$Shell(...)` | MPW shell variable | not implemented |
| `$$Type`, `$$ID`, `$$Name`, `$$Attributes` | current resource metadata | not implemented |

Apple restriction discovered on the emulator: a `$$CountOf(A)` reference
requires array `A` to be declared **lexically before** the reference. Both
Apple Rez and DeRez report `Can't find the array 'A'` otherwise. Our
implementation already accepted forward `$$CountOf` in Rez, and the symbolic
model makes it natural because the count is structural. This is an intended
superset.

Peek functions return **signed 32-bit values sign-extended from the requested
width**, not raw unsigned bit patterns. Observed: `$$BitField(label, 0, 1)`
over a set bit returns `-1`; `$$Byte` over `0xFF` returns `-1`; `$$Word` over
`0xFFFF` returns `-1`. Mask the result when an unsigned value is wanted. The
documented `numberOfBits <= 32` limit is not enforced by Apple Rez 2007:
`$$BitField(label, 0, 0)`, `$$BitField(label, 0, -1)` and
`$$BitField(label, 0, 33)` all compiled and returned `0` in the probe. Treat
sizes outside 1..32 as undefined and emit a diagnostic in new code.

"Environment variables" in the manual means the predefined Rez variables and
functions, not shell environment variables. They are listed in the "Variables
and functions" section (p. 41 of the DocViewer document):

- string-valued: `$$Date`, `$$Time`, `$$Name`, `$$Version`, `$$Format(...)`,
  `$$Resource(...)`, `$$Shell(...)`;
- numeric-valued: `$$Day`, `$$Hour`, `$$Minute`, `$$Month`, `$$Second`,
  `$$Weekday`, `$$Year`, `$$Attributes`, `$$ID`, `$$Type`;
- `$$Shell("name")` is the only true shell-environment accessor; the date/time
  ones are clock values;
- `$$ResourceSize` is direction-dependent: while Rez'ing it is the number of
  bytes compiled so far; while DeRez'ing it is the total resource size. The
  `KSWP` schema in `Script.r` documents this explicitly and uses the
  preprocessor's `DeRez` value (0 while Rez'ing, 1 while DeRez'ing) to adjust
  an array count (`array [$$ResourceSize / 4 - DeRez]`). This is direct corpus
  evidence that array-size expressions are evaluated *after* the array's
  elements in Rez, and that `DeRez` is a meaningful preprocessor symbol.

Operators implemented by the parser at the time of research: `( )`, unary
`-`, unary `~`, `*`, `/`, `+`, `-`, `<<`, `>>`, `&`, `^`, `|`, `==`, `!=`.
Missing vs. the manual: `%`, `>`, `>=`, `<`, `<=`, unary `!`, `&&`, `||`.
Precedence matched the manual (notably `+` binds tighter than `<<`).

Strings: adjacent string literals concatenate; `$"..."` is a hex string
(spaces ignored, nibbles); `$$read` can be used where a string is expected.
Escape handling was partial: `\n`, `\r`, `\t`, octal (`\ooo`, only if the
first digit is 0-3), `\0xXX`, `\$XX`; missing `\b`, `\f`, `\v`, `\?`, `\'`,
`\"`, decimal `\0Dddd`, and binary `\0Bbbbbbbbb`.

### The inverse relationship (Rez vs. DeRez)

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

### Resource specs and attributes

```rez
resource 'TYPE' (id [, "name"] [, attribute ...]) { ... };
data     'TYPE' (id [, "name"] [, attribute ...]) { ... };
```

- `TYPE` is a 4-character literal (`'STR '`, `'APPL'`, ...), stored as a
  32-bit value (`ResType`). It is case-sensitive.
- `id` is a signed 16-bit resource ID. `65535` and `-1` denote the same
  resource; `ResRef` stores `short`, so be careful when printing.
- The name is a Pascal string represented by the Resource Manager; it should
  not exceed 255 characters.
- Attribute keywords map to the classic bits:
  `sysheap`/`appheap` = 0x40, `purgeable`/`nonpurgeable` = 0x20,
  `locked`/`unlocked` = 0x10, `protected`/`unprotected` = 0x08,
  `preload`/`nonpreload` = 0x04, `changed`/`unchanged` = 0x02.
  Defaults are `appheap`, `nonpurgeable`, `unlocked`, `unprotected`,
  `nonpreload`, `unchanged`. Bit 0x01 (compressed) and 0x80 are reserved;
  Rez must not set them. Rez should refuse to override a `protected` resource
  unless `-ov` is given (not implemented at time of research).
- The parser accepted attributes in any order and evaluated the ID and name
  with a null context at parse time.
- Rez overwrites an existing resource of the same type/ID without warning.
  `-a` appends; `change`/`delete` are the only ways to rename/remove existing
  resources and were not implemented.
- **Resource-body separators:** Apple Rez accepts only commas between data
  items in a resource body (a trailing `;` is tolerated, but `128; x;` is a
  syntax error); see "Resource-body separators" below. Our parser accepts
  semicolons there, and our own `LaunchAPPLServer.r` relied on that. This is
  kept as an intentional superset, but the sample files were normalised to
  Apple syntax so they can be used as differential-test inputs
  (`0d1a863613`).

### Deferred statements and functions

These are documented by Apple and were not implemented at the time of
research. None is needed for the core rewrite; they are feature work, not
architecture.

- **`include`** (resource-file include, distinct from `#include`):
  `include "file" [type [(name | id[:id])]];` copies resources from another
  resource file into the output. Variants include `include "file" not type;`
  (all resources except a type), `include "file" type1 as type2;` (rename the
  type), and `include "file" type1 (name/id[:id]) as type2 id [,name]
  [,attrs];`. The special variables `$$Type`, `$$ID`, `$$Name`,
  `$$Attributes` are available in the `as` clause. This is a compile-time
  resource copy, not a text include.
- **`read`**: `read 'TYPE' (id [,name] [,attrs]) "file";` reads a file's
  **data fork** and stores it as a resource of the given type/ID. The CLI's
  `--data` copies a data fork into the output file, and `--copy` copies
  resources, but the `read` statement itself was not parsed.
- **`change`**: `change type1 [name | id[:id]] to type2 id [,name] [,attrs];`
  changes the type/ID/name/attributes of resources already in the output file.
  Only meaningful with append (`-a`). `$$Type/$$ID/$$Name/$$Attributes` are
  available.
- **`delete`**: `delete type [name | id[:id]];` removes resources from the
  output file; only meaningful with append.
- **`$$PackedSize(start, rowBytes, rowCount)`**: calls the ToolBox
  `UnpackBits` algorithm `rowCount` times on the data at `start` and returns
  the unpacked size in bytes. The manual says to use it only when decompiling;
  it is needed for `Pict.r`/`PictUtils.r`. It requires a PackBits decoder over
  the input bits, so it is naturally a DeRez feature.
- **`$$Resource("file", 'type', id | "name")`**: reads one resource from
  another resource file and returns its data as a string. Used by the
  `MixedMode.r` `fdes`/`sdes` comments to embed 68K code. Straightforward to
  implement on top of `ResourceFile`.
- **`$$Format("format", args...)`**: printf-like formatting into a string
  (at most 20 arguments). Useful for generating version strings.
- **Date/time variables** (`$$Date`, `$$Time`, `$$Day`, ...): clock values.
  `$$Shell("name")` is the only actual shell-environment accessor.

## Corpus: what real type definitions use

### Universal Interfaces 3.4 (81 `.r` files)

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

At the time of research, the parser status when compiling each file as
type-only input was: **68 of 81 parse**. Failures:

| File(s) | Cause |
|---|---|
| `Components.r`, `Cmdo.r`, `QTStreamingComponents.r`, via `ApplicationServices.r`, `Carbon.r`, `CoreServices.r`, `ImageCodec.r`, `QuickTime.r` | `cstring` not supported |
| `CommResources.r` | `case Read:` — keyword used as an identifier |
| `OSUtils.r` | `boolean or, and;` — keywords used as identifiers |
| `PictUtils.r`, `Pict.r` | `$$PackedSize` not tokenized/implemented |
| `SIOW.r` | includes a non-existent `SIOW.h` (not a Rez issue; also the failure path core-dumped) |

Representative hard schemas:

- **`Fonts.r` `FONT`** (the issue #250 schema): peeks into labels, dynamic
  bitmap length, dynamic location/width table lengths, optional conditional
  arrays based on `FontType` bits.
- **`Fonts.r` `FOND`**: mixed forward labels (`WidthTable[1] >> 3`), labels
  inside nested arrays, conditional arrays, `$$Long(CharCodeOffset[1])`, and
  the same label name used for an outer array and an inner table.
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
  labels; comparisons `<`/`>=` (not parsed at the time of research).
- **`Collections.r` `flac`**: documented as Rez-able but not DeRez-able due to
  multiple forward labels.

### Self-referential ("ppat-style") length expressions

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

Observed Apple behavior:

- **Rez compiles** the synthetic cycle `Start: hex string [(End-Start)>>3];
  End: hex string;` with a 4-byte literal and writes exactly those 4 bytes.
  The supplied content length is therefore the base; the self-referential
  expression is ignored/deferred when it cannot be resolved.
- **DeRez fails** with `Undefined variable (End) not allowed in expression.`
  and emits a `data` statement. DeRez parity does not require solving
  self-referential lengths; the `data` fallback is acceptable and matches the
  manual's statement about undefined forward labels.

Conclusion: support self-referential lengths in **Rez** via a content-length
fallback (otherwise `itl1`/`itl2`/`itl4` and the old templates are unusable);
for **DeRez**, falling back to `data` is fine and matches Apple.

### Samples and LaunchAPPL server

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

## Observed behavior of the historical two-pass implementation

This section records research findings about the implementation that the
symbolic core replaced. It is kept here because it explains the language
behaviors and the failure modes that motivated the rewrite.

### Front end at the time of research

- `RezLexer.cc` / `RezLexerNextToken.cc`:
  - Boost.Wave preprocessed `#include` and macros, then tokens were translated
    to Rez tokens. Keywords were matched case-insensitively by lowercasing.
  - Predefined macros: `DeRez=0`, `Rez=1`, `true=1`, `false=0`, `TRUE=1`,
    `FALSE=0`. Wave macros are case-sensitive, but Rez macros are not.
    `Icons.r` uses `#if derez`; it worked for Rez only accidentally (lowercase
    `derez` was undefined and therefore 0).
  - `preFilter()` stripped trailing junk after `#endif` and converted
    `\$XX` escapes to `\0xXX`.
  - Number handling: decimal, `0x`, `0b`, leading-zero octal, `$ABCD` (hex).
  - String escapes were partial: `\n`, `\r`, `\t`, octal (`\ooo`, only if the
    first digit is 0-3), `\0xXX`, `\$XX`. Missing: `\b`, `\f`, `\v`, `\?`,
    `\'`, `\"`, decimal `\0Dddd`, binary `\0Bbbbbbbbb`.
  - Keyword/identifier collision: `or`, `and`, `read`, etc. always became
    tokens, so they could not be used as symbol/case names. This broke
    `OSUtils.r` and `CommResources.r`.
  - Known bug: `KEYWORD(PSTRING, "wstring")`.
  - There was no `CSTRING` token.
- `RezParser.yy`:
  - Built `TypeDefinition` (`FieldList`) and `CompoundExpr` resource bodies.
  - `type ... as ...` copied the `shared_ptr` of the target schema.
  - Resource bodies were flat `CompoundExpr`s; commas and semicolons were
    equivalent; trailing separators were allowed.
  - Resource ID, name, and attributes were evaluated at parse time with a null
    compiler context (`evaluateInt(nullptr)` / `evaluateString(nullptr)`), so
    IDs/names could not depend on compile state (and a label/identifier in an
    ID would dereference null in `IdentifierExpr::lookup`).
  - Attribute parsing supported identifier keywords and string names, not
    numeric attribute expressions.
  - `data` supported only string expressions (including `$"..."`,
    concatenation, `$$read`), which was sufficient for raw data.
- `RezWorld.cc`:
  - Held `map<TypeSpec, TypeDefinitionPtr>`; `getTypeDefinition` preferred an
    ID-specific schema, then an unqualified one.
  - `addResource` immediately constructed a `ResourceCompiler` and compiled.
  - `addData` added a `Resource` directly.

### Historical schema and expression model

Old schema AST (`ResourceDefinitions.h`):

```text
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

- `SimpleField::needsValue()` was `!value`; only an anonymous `= expr` set
  `value`. Named `name = expr` entries went into `namedValues`.
- `addNamedValue(name)` implemented implicit consecutive values via a
  `BinaryExpr(PLUS, previous, 1)`.
- `attrs` was parsed but `hex`/`literal`/`binary`/`unsigned` were ignored by
  the compiler; `key` was ignored entirely.
- `wide` was parsed and then thrown away.

Old expressions (`Expression.h` / `Expression.cc`): `IntExpr`, `StringExpr`,
`CompoundExpr`, `CaseExpr`, `BinaryExpr`, `UnaryExpr`, `IdentifierExpr` (with
subscripts), `CountOfExpr`, `ArrayIndexExpr`, `ReadExpr`, `PeekExpr`, and
`UnimplementedExpr`.

- `evaluateInt/evaluateString` took a `ResourceCompiler*`.
- `IdentifierExpr::evaluateInt` returned 0 unconditionally in the pre-pass,
  even for labels/values that were already defined. This is the direct cause
  of the FONT explosion.
- `IdentifierExpr::lookup` built `Subscripts` by evaluating arguments; then
  `ResourceCompiler::lookupIdentifier` checked the current field's named
  values first, then the global label map.
- `CountOfExpr` called `ctx->getArrayCount(name)` and asserted no subscripts.
- `ArrayIndexExpr` called `ctx->getArrayIndex(name)`.
- `PeekExpr` evaluated its address expression (a label), added the offset, and
  called `ctx->peek(bitPos, size)`.
- `ReadExpr` read a file relative to the process CWD, not the include path.

### Historical compiler state

```text
BinaryOutput: currentOffset, data, prePassData, prePass
ResourceCompiler:
    world, typeDefinition, body
    labelValues: map<(name, Subscripts), ExprPtr>   // labels -> IntExpr(offset)
    arrayCounts: map<(name, Subscripts), int>
    curArrayIndices: map<name, int>                 // not a stack
    currentField, currentSubscripts
```

Compilation and field behavior:

- `compile()` ran `reset(true); typeDefinition->compile(body, this, true);`,
  then `reset(false); typeDefinition->compile(body, this, false);`.
- `reset(false)` moved pass-1 `data` into `prePassData` and cleared `data`.
  `problem()` was suppressed in pass 1.
- `write(nBits, value)` wrote bits MSB-first; `mask = 1 << (nBits-1)` was
  undefined behavior for `nBits == 0`.
- `peek(bitPos, size)` combined current `data` with `prePassData` and
  zero-filled beyond both.
- `FieldList::compile` walked fields; each field that `needsValue()` consumed
  the next item from the flat `CompoundExpr`; otherwise it called
  `compile(nullptr)`. It reported "not enough values"/"extra value" in pass 2.
- `SimpleField::compileInt` took its width from the type (bitstring used
  `arrayCount->evaluateInt()`) and its value from `value ? value : expr`.
- `SimpleField::compileString` evaluated the content; if `arrayCount` or `char`
  was present, it evaluated `requestedSize` and truncated or **padded** the
  string to that size; `pstring`/`wstring` wrote a clamped length header. The
  FONT bug happened in the `str.insert(...)` padding.
- `SimpleField::compileCompound` handled `point`/`rect` as 2 or 4 x 16-bit.
- `ArrayField::compile` iterated over the flat item list until it was
  exhausted; each iteration consumed exactly the fields of one element that
  needed a value. The declared `[expr]` count was only checked with
  `assert(expected == iterations)` in pass 2. If no field in the element
  needed a value, the loop never advanced `i`, causing an infinite loop for a
  non-empty body.
- `SwitchField::compile` used `cases[caseExpr->tag]` (operator[] could insert
  null), asserted the case existed, and ignored `key`.
- `LabelField::compile` stored `IntExpr(currentOffset)`.
- `FillAlignField::compile` wrote zeros; align computed padding from
  `compiler->tell()`.
- `beginArrayScope` recorded `arrayCounts[(name, currentSubscripts)]` and also
  overwrote the global `(name, empty)` entry with the current instance's count,
  then pushed the index onto `currentSubscripts`.
- `getArrayCount` searched from the current subscript path outward, returning
  the first match, else 0.
- `curArrayIndices` was a simple map, so recursive/nested arrays with the same
  name would clobber each other.

### The two-pass model

- `ResourceCompiler::compile()` ran a pre-pass (`reset(true)`) and a real pass
  (`reset(false)`).
- In the pre-pass, `IdentifierExpr::evaluateInt` returned 0 unconditionally,
  even for labels or values that were already defined.
- Labels defined in pass 2 overwrote pass-1 values as the pass proceeded, so
  forward references in pass 2 still saw pass-1 offsets.
- There was no third pass, no convergence check, and no consistency check
  between pass-1 and pass-2 bytes.
- `peek(bitPos, size)` combined current-pass data with pre-pass data and
  zero-filled beyond both.

### What the two-pass design assumed

It worked when:

1. Every size/length used for layout could be computed in pass 1 using only
   constants and backward labels/peeks, or the pass-1 value was "close enough"
   that pass-2 forward label references remained correct.
2. Reading back data in pass 2 for `$$Word`/`$$Long`/`$$BitField` saw either
   current-pass data or correct pass-1 data at the same offsets.
3. `$$CountOf` values were structural and thus identical in both passes, or
   pass-1 side tables were sufficient.
4. No data-dependent size differed between passes in a way that affected a
   forward label used earlier.

Issue #250 violates (1) catastrophically. Many `FOND`/`icns`/`cfrg` schemas
worked only because their dynamic sizes were derived from forward labels used
in computed fields, which did not influence layout, or from values whose
pass-1 evaluation happened to be irrelevant.

### Lost information

- Comma vs semicolon was lost; element boundaries in arrays were inferred from
  "how many fields need values". This could not represent all-constant
  elements (`{;}`) or variable-arity elements robustly.
- `wide` was lost.
- `key` was parsed but not attached to the field in a usable way.
- No source location on all AST nodes (only fields and expressions).
- No distinction between "unknown yet" and "known 0" in evaluation.
- No mode flag for Rez vs DeRez in the lexer/preprocessor or parser.

### Issue #250 in detail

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

`$$Word`/`$$BitField` are bit-level reads, and the length expression's result
is in bytes for strings.

The input file (`test.r`, 221 lines, attached to the issue) has one `FONT`
resource:

- Flags select `doExpandFont`, `proportionalFont`, `blackFont`,
  `notSynthetic`, `nofctbRsrc`, `oneBit`, `noCharWidthTable`,
  `noImageHeightTable`. Each of these is the first symbol in its boolean
  declaration, so it maps to 0. The only 1-bits are the two reserved
  `boolean = 1` fields at bit 0 and bit 3. Flags word = `0x9000`.
- The 11 integer inputs are `0, 40, 16, 0, 0, 16, 16, 16, 0, 0, 9`. With
  `Offset` computed, this maps to `FirstChar=0`, `LastChar=40`,
  `widthMax=16`, `kernMax=0`, `negDescent=0`, `rectWidth=16`, `Height=16`,
  `ascent=16`, `descent=0`, `leading=0`, `RowWords=9`.
- The hex string is 18 lines x 16 bytes = **288 bytes**.
- `LastChar - FirstChar + 3 = 43`; both provided arrays have 43 elements.
- The two optional arrays are empty (`{ }`), consistent with flag bits 14/15
  being 0.
- Header size: 16 bits flags + 12 integer-sized fields (`Offset` included) =
  208 bits. Bitmap 288 bytes. Location table 43*16 bits. WidthTable starts at
  3200 bits = 400 bytes; `Offset` field is at bit 128; the computed offset
  `(3200 - 128)/16 = 192`.

Correct values:

```text
RowWords = 9, Height = 16
bitmap bytes = (9 << (depthBits + 1)) * 16 = (9 << 1) * 16 = 288
depthBits = $$BitField(FontType, 12, 2) = 0
```

What pass 1 actually computed:

```text
FontType  -> 0
RowWords  -> 0
Height    -> 0

$$Word(RowWords)              -> peek(0, 16) = FontType = 0x9000
$$Word(Height)                -> peek(0, 16) = 0x9000
$$BitField(FontType, 12, 2)   -> peek(12, 2) = 0

(0x9000 << (0 + 1)) * 0x9000
= 0x12000 * 0x9000
= 73728 * 36864
= 2,717,908,992 bytes
```

`SimpleField::compileString` saw a 288-byte literal and a requested size of
about 2.72 GB, so it called `str.insert(str.end(), 2,717,908,704, '\0')`.

- Under `ulimit -v 1000000`, this threw `std::bad_alloc`, caught by the
  top-level `catch(...)` in `Rez.cc`, printing `unknown error`.
- Without a limit, it allocated or thrashed, then wrote about 21.7 billion bits
  one at a time through `BinaryOutput::write`, so it appeared hung.

The array-count expressions also mis-evaluated in pass 1
(`$$Word(LastChar) - $$Word(FirstChar) + 3` became `peek(0)-peek(0)+3 = 3`),
but `ArrayField::compile` ignored the count for iteration and used the 43
supplied elements, so that part was harmless here.

Why a correct pass 2 would have produced the right bytes:

- At the point of the hex string in pass 2, `RowWords` and `Height` had
  already been redefined with pass-2 offsets and their input values (9 and 16)
  were in `data`.
- `$$Word` read current-pass data at those offsets.
- `$$BitField(FontType, 12, 2)` read the flags (0).
- The length resolved to 288. The content was already 288 bytes.
- The label `WidthTable` used by the computed `Offset` field was still the
  pass-1 value until pass 2 reached it, but in this schema pass-1 and pass-2
  layouts before it would agree if pass 1 had not exploded.

So this particular bug was caused by pre-pass zeroing, not by the schema being
impossible to compile. The general class remains: any size that needs more
than two rounds to settle, or any cycle, was mishandled.

Related latent failures in the historical code:

- **Infinite loop**: an array whose element has no value-consuming fields, with
  a non-empty body (`ArrayField::compile` never advanced `i`).
- **`assert` crashes**: out-of-range `$$CountOf`/declared array counts,
  unknown switch tags, non-compound array data, zero-length `write()`.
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

### The EVIL example: forward `$$CountOf` and label dependencies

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

- `$$CountOf(A)` is structural in Rez: A has 5 supplied elements, so the hex
  string is 5 bytes. The forward lexical position of A does not matter.
- `SomeLabel` is 5 bytes after the resource start: bit offset 40.
- The trailing `integer = SomeLabel` must therefore write 40 (0x0028).

The historical two-pass Rez compiled this exact example correctly:

```text
0000 0011  01 02 03 04 05  000A 0014 001E 0028 0032  0028
```

- Pass 1: `$$CountOf(A)` was 0 (A not yet visited), so string length 0.
- Pass 2: A's pass-1 array count was 5, so string length 5. `SomeLabel` was
  redefined in pass 2 before the trailing integer, so the trailing value was
  correct. The string's size changing between passes did not matter because
  no forward reference to `SomeLabel` occurred.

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

The historical Rez silently produced inconsistent output: the first integer
was `0x0010` (16, the pass-1 position of `SomeLabel` after a zero-length
string), while the trailing integer was `0x0038` (56, the correct pass-2
position):

```text
0000 0013  01 02 03 04 05  0010  000A 0014 001E 0028 0032  0038
                                  ^^^^                        ^^^^
```

This is the two-pass failure in its purest form: the same label has two
different values within one resource. A third fixed-point pass would correct
it (the layout is stable: count=5, string=5 bytes, label=56), but a lazy
symbolic graph resolves it directly.

In the **DeRez** direction the example is even more interesting. The string
has no length header, and its length is `$$CountOf(A)`. Let N = CountOf(A):

- string: N bytes;
- array: N integers = 2N bytes;
- trailing integer: `SomeLabel` = 8N bits.

So the resource size is `3N + 2` and the trailing value is `8N`: either
observation fixes N from the blob. This is the equation/label-difference model
in the architecture document. If the solver is not implemented, correct
behavior is the `data` fallback.

Apple behavior:

- Apple Rez rejects the type with `Can't find the array 'A'.` — a
  `$$CountOf(A)` reference requires A to be lexically declared before it.
- Apple DeRez likewise reports `Can't find the array 'A'.` and emits a `data`
  statement, even though a generator type can produce the exact 17-byte
  resource. It does not attempt the equations.
- We intentionally exceed this: forward `$$CountOf` is natural in our model
  (structural in Rez; an equation in DeRez).

The type code must be written `'EVIL'` (single quotes), not `"EVIL"`; Rez type
codes are 4-character literals.

## Apple Rez/DeRez experiments on the emulator

### Access

```sh
ssh virtualtiger
```

- Host: Mac OS X 10.4.11 (Darwin 8.11.0), PowerPC.
- Tools: `/Developer/Tools/Rez`, `/Developer/Tools/DeRez` (Sep 2007).
- Standard RIncludes: `/Developer/Headers/FlatCarbon/`; framework versions
  live under
  `/System/Library/Frameworks/ApplicationServices.framework/.../QD.framework/.../Headers/`.
- `DeRez` needs `-i /Developer/Headers/FlatCarbon` for `#include` files.
- **Write only under `~/RezExperiments/`.** Experiments live in
  `~/RezExperiments/{seps,strings,countof,openarr,labels,menu,font,cycles}/`.
- The SSH connection occasionally times out during banner exchange; retry.
- The connection does not use a post-quantum key exchange; OpenSSH prints a
  harmless warning on each connection.

### Issue #250 (`FONT`)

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
  uses the first symbol as value 0. Only the two `boolean = 1` reserved bits
  are 1.
- The bitmap is 288 bytes; both tables have 43 elements; the optional arrays
  are empty. Apple DeRez reproduces the original source (modulo comments).
- This is a golden fixture for issue #250: our Rez must produce the same
  bytes; our DeRez must at least round-trip them.

### Self-referential lengths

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

### Comma / semicolon semantics (all-constant elements)

Type: `array { integer = 0; }` (no value-consuming fields). The data below is
the content of the array group (the inner braces in the resource body).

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

So the choice of delimiter is not dictated by the type declaration; it is a
property of the data, and DeRez canonicalises it.

### Resource-body separators

Apple Rez rejects semicolons between data items in a resource body:
`resource 'F' (2) { 128; x };` is an error, while `{128, x;}` is accepted.
Our own `LaunchAPPLServer.r` used semicolons between data items, so this is a
deliberate superset we keep.

### String length indicators

Type: `hex string[4]; hex string[2]; pstring[4]; pstring[2]; string[4];
wstring[3];` with short/long data.

- `hex string[4]` pads with zero bytes; `hex string[2]` truncates with
  `Warning: String too large, N bytes truncated.`
- `pstring[4]` pads with NULs; `pstring[2]` truncates with a warning.
- `string[4]` pads; `wstring[3]` truncates with a warning.
- DeRez prints only the logical string; recompiling re-creates the padding.

### `$$CountOf` recovery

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

### Label-difference equations

| Type shape | DeRez result |
|---|---|
| Pre-array `integer = (End - Start)/16; Start: array A {integer;}; End: integer=0;` | `data` fallback |
| Post-array `array A {integer;}; integer = $$CountOf(A)-1; integer=0;` | parsed (3 elements) |
| Post-array `Start2: array A {integer;}; End2: integer=(End2-Start2)/16-1; integer=0;` | parsed (3 elements) |
| Pre-array `integer = $$CountOf(A)-1; array A {pstring;};` | parsed (3 pstrings) |
| Post-array `array A {pstring;}; integer=$$CountOf(A)-1; integer=0;` | parsed (3 pstrings) |

Apple can use post-array information and pre-array `$$CountOf` equations, but
not pre-array general forward-label equations. A graph-based design can cover
the latter too, but that is future work.

### Open-ended arrays

- `MENU` (anonymous array, element min size 5 bytes, followed by `byte = 0`):
  decompiles correctly (2 items).
- Anonymous array + computed constant in a synthetic small type:
  `array { pstring; }; integer = 0;` -> `data` fallback.
  `array { integer; }; integer = 0;` -> `data` fallback.
- Named array + value field: `array A {integer;}; integer;` -> parsed.
- Named array at end, no CountOf: `array A {integer;};` -> parses 2 of 3 and
  prints `Extra bytes follow...`; named `array A {pstring;};` at end -> `data`.
- Anonymous array at end: parses to end.

Apple's heuristics are conservative and not fully consistent. A correct
decoder with backtracking and a `data` fallback is preferable to chasing exact
parity.

### `$$ResourceSize`

Not empirically tested, but `Script.r`'s `KSWP` comment states:

- Rez: `$$ResourceSize` is the number of bytes compiled so far; the array-size
  expression is evaluated after the array elements are parsed.
- DeRez: `$$ResourceSize` is the total resource size, known from the start.
- `DeRez` is a preprocessor symbol (0 during Rez, 1 during DeRez).

The `KSWP` type uses this deliberately:
`wide array [$$ResourceSize / 4 - DeRez] { ... }` followed by 4 bytes of fill.

### Appendix E cross-check (numeric and syntax probes)

Probes were compiled with `/Developer/Tools/Rez` on `virtualtiger`; values were
read back with `DeRez` using an inspection type of the same width. These probes
are encoded as `Rez/Test/TypeSystemRegressions.r` and
`TypeSystemRegressions.cmake`. Highlights:

| Probe | Result |
|---|---|
| `4294967295` vs `-1` | both `0xFFFFFFFF`; `==` is true, `/2` is `0` for both |
| `-7/2`, `-7%2` | `-3`, `-1` (truncation toward zero) |
| `4294967295 > 0` | `0` (signed comparison) |
| `1<<32`, `-1>>32` | `0`, `-1` (arithmetic shift with sign fill) |
| `2147483647+1`, `65536*65536` | wrap to `0x80000000`, `0` |
| `-2147483649` | `0x7FFFFFFF` (unary minus on wrapped magnitude) |
| `byte = 256`, `integer = 65536` | rejected: `too big to fit` |
| `byte = 4294967295` | accepted, writes `0xFF` |
| `unsigned byte = -1` | accepted, writes `0xFF` |
| `bitstring[33]` (literal or computed) | rejected: `1<=n<=32` |
| `bitstring[1] = 2` | rejected; `bitstring[1] = -1` accepted |
| `bitstring[31] = 2147483647` | signed DeRez prints `-1`; `unsigned` prints `0x7FFFFFFF` |
| `$$Byte(label)` over `0xFF` | `-1` (sign-extended) |
| `$$BitField(label,0,33/0/-1)` | compiles, returns `0` |
| `char = 'A'` | rejected; `char = "A"` accepted |
| `string[0]`, `pstring[0]`, `wstring[65536]` | rejected with the documented length ranges |
| `byte; align word; byte; byte; byte;` | `11 00 22 33 44` (one-shot align) |
| `array [2] { byte; byte; }` with flat body | rejected; braced array group required |

Contradictions / errata found in Appendix E:

- The `align` sentence "affects all data ... until the next align statement" is
  not what Rez does; it pads once (see above).
- The `'STR#'` array example omits the braces that Rez requires around array
  data; the observed form is `{ { "this", ... } }`.
- Table E-1's decimal/hex ranges and the operator table have presentation/OCR
  artifacts (`-expr` twice, hex range shown as `0x7FFFFFFF .. 0x80000000`). The
  observable rule is the 32-bit model above.
- `boolean` is documented as `unsigned bitstring[1]`, but Rez accepts
  `boolean = -1`; this is consistent with `unsigned` being ignored by Rez, and
  only affects how DeRez prints the bit.

### EVIL example

Local historical `Rez` results for the examples above:

- `EVIL` compiles correctly: 17 bytes, string `01 02 03 04 05`, five integers,
  trailing label `0x0028` (40).
- `EVI2` (a pre-array `integer = SomeLabel`) is silently wrong: the pre-array
  field is `0x0010` (16) while the trailing field is `0x0038` (56). Expected:
  both should be 56.

Apple results:

- `Rez evil.r` fails with `Can't find the array 'A'.` Apple requires A to be
  lexically declared before a `$$CountOf(A)` reference.
- `DeRez` on the equivalent 17-byte resource (generated with a compatible
  temporary type) also reports `Can't find the array 'A'.` and emits a `data`
  statement. It does not solve the equations.
- A control test with the array declared before `$$CountOf(A)` compiles fine,
  including a forward label used in a computed field. So the Apple restriction
  is specifically about `$$CountOf`'s array declaration order, not forward
  labels in general.

Target behavior: compile both EVIL and EVI2 correctly (forward `$$CountOf` is
structural in Rez), and solve the DeRez equations where possible. Until a
general solver exists, `data` is the correct fallback.

## Reproduction and observation commands

Host tool build (at the time of research):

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

The `bad_alloc` confirms that the hang was a giant allocation, not an infinite
parser loop.

Existing tests at the time of research:

```sh
ctest --test-dir build/build-host -R Rez --output-on-failure
```

Only `Rez/Test/UnitTests.cc` existed and it tested the lexer and `BinaryOutput`
only. There were no golden compile tests. `Rez/Test.r` was a stale hand test
that `#include`s a non-existent absolute path (`CExamples/Sample.r`); it was
not wired into CTest. The `test.r` in the issue is a different file (the
decompiled `FONT`).

## Glossary

- **Schema / type definition**: the parsed `type ...` template.
- **Resource body / data tree**: the values supplied in `resource ... { }`.
- **Layout**: the ordered, sized tree of fields/elements representing the
  output bit stream.
- **Label**: a named bit offset in a type declaration; indexed inside arrays.
- **Numeric value**: a 32-bit signed two's-complement integer. A field's
  width only range-checks the value on assignment; `unsigned` changes only
  DeRez's display, never the stored bits.
- **Peek**: reading bits from the resource at a label (`$$Word` etc.).
- **CountOf / ArrayIndex**: structural array metadata exposed to expressions.
- **Rez direction**: data tree -> bits. **DeRez direction**: bits -> data tree.
- **Pass**: one full traversal/write of the resource in the historical
  implementation. The symbolic design replaces passes with lazy dependency
  resolution.
- **`data` fallback**: a raw resource statement whose recompilation is
  byte-identical; used whenever typed decompilation is unsafe or ambiguous.

## Reference material

- `/home/wolfgang/LegacyDocs/030-0787-A_AUX_Toolbox_Macintosh_ROM_Interface_1990.pdf`,
  Appendix E, "Resource Compiler and Decompiler" (E-1..E-49). Extract with
  `pdftotext -layout`; the OCR is imperfect but the syntax tables are legible.
- `/home/wolfgang/Projects/LegacyDocs/Rez Documentation/DeRez and Rez`
  (extract with `tr '\r' '\n' | strings`).
- `build/toolchain/universal/RIncludes/*.r` — schemas.
- `Samples/**/*.r`, `LaunchAPPL/Server/*.r`, `libretro/*.r` — data/schemas.
- GitHub issue #250 and its attachment
  `https://github.com/user-attachments/files/15524118/test.r.txt`.
- Mac OS X 10.4 emulator (`ssh virtualtiger`) with Apple's
  `/Developer/Tools/Rez` and `/Developer/Tools/DeRez`.
