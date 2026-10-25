/* Regression cases for the symbolic core.
 *
 * EVIL: forward $$CountOf and a label after the string.
 * EVI2: a forward label reference plus a forward $$CountOf.
 * xyzy: all-constant array elements, where the delimiters determine the
 *       element count (the documented Apple examples).
 * PPAT: a self-referential string length, which falls back to the content.
 */

type 'EVIL' {
    hex string [$$CountOf(A)];
SomeLabel:
    array A { integer; };
    integer = SomeLabel;
};

resource 'EVIL' (1) { $"0102 0304 05", {10,20,30,40,50} };

type 'EVI2' {
    hex string [$$CountOf(A)];
    integer = SomeLabel;
SomeLabel:
    array A { integer; };
    integer = SomeLabel;
};

resource 'EVI2' (1) { $"0102 0304 05", {10,20,30,40,50} };

type 'xyzy' { array Increment { integer = $$ArrayIndex(Increment); }; };

resource 'xyzy' (0) { { } };
resource 'xyzy' (1) { { , } };
resource 'xyzy' (3) { { ;; } };
resource 'xyzy' (4) { { ; } };

/* Self-referential string length (the ppat idiom). The equation L = L has no
 * unique solution; Rez falls back to the supplied content length. */
type 'PPAT' {
PixelData:
    hex string [(ColorTable - PixelData) / 8];
ColorTable:
    integer;
};

resource 'PPAT' (1) { $"0102 0304 0506 0708", 0 };
