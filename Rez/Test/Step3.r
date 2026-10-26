/*
 * Step 3 end-to-end fixture.
 *
 * 'FIXD', 'VARI', 'CSTR', and 'VARC' must decompile as typed resources.
 * Arrays are still outside the subset, so 'ARRY' must fall back to a data
 * statement.
 */

#include "Step3Types.r"

resource 'FIXD' (1) {
    7,
    {10, 20},
    0xFF,
    0x5A,
    'abcd',
    0xA,
    0xABCD
};

resource 'VARI' (2) {
    "hi"
};

resource 'CSTR' (4) {
    "hi"
};

resource 'VARC' (5) {
    "hi"
};

resource 'ARRY' (3) {
    { 1, 2 }
};
