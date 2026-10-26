/*
 * Numeric expression and field-width regressions.
 *
 * Every expected value here was observed with Apple Rez/DeRez on Mac OS X
 * 10.4 (see docs/ai/2026-10-18-rez-language-notes.md, "Appendix E
 * cross-check"). The resources contain only computed/constant fields; the
 * test script decompiles them as `data` and compares the raw bytes.
 */

/* 32-bit signed expression semantics. */

type 'E001' { longint = 4294967295; };
resource 'E001' (1) { };

type 'E002' { longint = -1; };
resource 'E002' (1) { };

type 'E003' { longint = 4294967295 / 2; };
resource 'E003' (1) { };

type 'E004' { longint = -1 / 2; };
resource 'E004' (1) { };

type 'E005' { longint = -7 / 2; };
resource 'E005' (1) { };

type 'E006' { longint = -7 % 2; };
resource 'E006' (1) { };

type 'E007' { longint = 7 / -2; };
resource 'E007' (1) { };

type 'E008' { longint = 7 % -2; };
resource 'E008' (1) { };

type 'E009' { longint = 4294967295 > 0; };
resource 'E009' (1) { };

type 'E010' { longint = 4294967295 < 0; };
resource 'E010' (1) { };

type 'E011' { longint = 4294967295 == -1; };
resource 'E011' (1) { };

type 'E012' { longint = -1 >> 1; };
resource 'E012' (1) { };

type 'E013' { longint = -8 >> 2; };
resource 'E013' (1) { };

type 'E014' { longint = -1 >> 32; };
resource 'E014' (1) { };

type 'E015' { longint = 1 << 32; };
resource 'E015' (1) { };

type 'E016' { longint = 1 << -1; };
resource 'E016' (1) { };

type 'E017' { longint = 2147483647 + 1; };
resource 'E017' (1) { };

type 'E018' { longint = 4294967295 * 2; };
resource 'E018' (1) { };

type 'E019' { longint = 65536 * 65536; };
resource 'E019' (1) { };

type 'E020' { longint = -2147483649; };
resource 'E020' (1) { };

type 'E021' { longint = -4294967295; };
resource 'E021' (1) { };

type 'E022' { longint = 4294967295 % 2; };
resource 'E022' (1) { };

type 'E023' { longint = 4294967295 / -1; };
resource 'E023' (1) { };

type 'E024' { longint = 0xFFFFFFFF / 2; };
resource 'E024' (1) { };

type 'E025' { longint = 2147483648; };
resource 'E025' (1) { };

type 'E026' { longint = -2147483648 / -1; };
resource 'E026' (1) { };

type 'E027' { longint = -2147483648 % -1; };
resource 'E027' (1) { };

/* Field widths and signed/unsigned spellings of the same bits. */

type 'W001' { byte = 255; };
resource 'W001' (1) { };

type 'W002' { byte = -1; };
resource 'W002' (1) { };

type 'W003' { byte = 4294967295; };
resource 'W003' (1) { };

type 'W004' { integer = 65535; };
resource 'W004' (1) { };

type 'W005' { longint = -2147483648; };
resource 'W005' (1) { };

type 'W006' { bitstring[8] = 255; };
resource 'W006' (1) { };

type 'W007' { bitstring[8] = -1; };
resource 'W007' (1) { };

type 'W008' { unsigned byte = -1; };
resource 'W008' (1) { };

type 'W009' { boolean = -1; fill bit[7]; };
resource 'W009' (1) { };

type 'W010' { bitstring[1] = 1; fill bit[7]; };
resource 'W010' (1) { };

type 'W011' { unsigned bitstring[8] = 255; };
resource 'W011' (1) { };

type 'W012' { unsigned integer = 65535; };
resource 'W012' (1) { };

/* Peek functions sign-extend from the requested width. */

type 'P001' { l: longint; longint = $$BitField(l, 0, 1); };
resource 'P001' (1) { -1 };

type 'P002' { l: longint; longint = $$Byte(l); };
resource 'P002' (1) { 0xFF000000 };

type 'P003' { l: longint; longint = $$Word(l); };
resource 'P003' (1) { 0xFFFF0000 };

/* align pads once at its position; it is not a persistent mode. */

type 'A001' { byte; align word; byte; byte; byte; };
resource 'A001' (1) { 0x11, 0x22, 0x33, 0x44 };

type 'A002' { align long; byte; byte; };
resource 'A002' (1) { 0x11, 0x22 };

/* char takes a string, not a numeric literal. */

type 'C001' { char = "A"; };
resource 'C001' (1) { };

/*
 * String prefixes, padding, and truncation (observed with Apple Rez).
 * A declared width is the content area; a pstring/wstring prefix holds the
 * logical length, not the padded width. Over-long content truncates with a
 * warning; a cstring only gains a terminator when there is room for it.
 */

type 'S001' { pstring[5]; };
resource 'S001' (1) { "abc" };

type 'S002' { pstring; };
resource 'S002' (1) { "abc" };

type 'S003' { pstring[2]; };
resource 'S003' (1) { "abc" };

type 'S004' { pstring[5]; };
resource 'S004' (1) { "" };

type 'S005' { wstring[5]; };
resource 'S005' (1) { "abc" };

type 'S006' { cstring[5]; };
resource 'S006' (1) { "abc" };

type 'S007' { pstring[5]; };
resource 'S007' (1) { "ab" };

type 'S008' { pstring[5]; };
resource 'S008' (1) { "abcdefg" };

type 'S009' { pstring[5]; };
resource 'S009' (1) { "abcde" };

type 'S010' { cstring[2]; };
resource 'S010' (1) { "abc" };

type 'S011' { cstring[2]; };
resource 'S011' (1) { "ab" };

type 'S012' { cstring[3]; };
resource 'S012' (1) { "ab" };

type 'S013' { string[2]; };
resource 'S013' (1) { "abc" };

type 'S014' { wstring[2]; };
resource 'S014' (1) { "abc" };
