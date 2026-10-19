/*
 * Step 1b semantics fixture.
 *
 * CSTR/CST2 exercise cstring parsing and byte semantics.
 * OPS exercises relational and modulo operators in constant fields.
 * KWID exercises a keyword used as a named value identifier.
 */

type 'CSTR' {
    cstring;
};
resource 'CSTR' (1) {
    "abc"
};

type 'CST2' {
    cstring[2];
};
resource 'CST2' (1) {
    "abc"
};

type 'OPS ' {
    integer = (1 < 2) * 10 + (3 >= 3);
    integer = 7 % 4;
};
resource 'OPS ' (1) {
};

type 'KWID' {
    boolean or, and;
};
resource 'KWID' (1) {
    or
};
