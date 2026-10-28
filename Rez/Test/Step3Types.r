/*
 * Step 3 type definitions: fixed-size fields only.
 *
 * FIXD exercises scalars, named values, display attributes, point, fill,
 * align, constants, and labels.
 * VARI exercises an undeclared pstring and CSTR/VARC exercise cstrings, whose
 * sizes come from their prefix and terminator respectively.
 * SWCH selects a branch by the key constant declared inside each case.
 * ARRY is an open-ended array, closed by the tail decision.
 */

type 'FIXD' {
    integer zero, one, two, seven = 7;
    point spot;
    hex byte flags;
    binary byte mask;
    literal longint tag;
    bitstring[4] lowbits;
    integer = 0x1234;
    fill byte[1];
    align word;
    unsigned integer value;
};

type 'VARI' {
    pstring;
};

type 'CSTR' {
    cstring[6];
};

type 'VARC' {
    cstring;
};

type 'TAIL' {
    integer;
    string;
};

type 'SWCH' {
    switch {
        case one:
            integer = 1;
            integer;
        case two:
            integer = 2;
            longint;
    };
};

type 'ARRY' {
    array { integer; };
};
