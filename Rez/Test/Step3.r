/*
 * Step 3 end-to-end fixture.
 *
 * 'FIXD' must decompile as a typed resource. 'VARI' and 'ARRY' must fall
 * back to data statements.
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

resource 'ARRY' (3) {
    { 1, 2 }
};
