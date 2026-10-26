/*
 * Step 3 type definitions: fixed-size fields only.
 *
 * FIXD exercises scalars, named values, display attributes, point, fill,
 * align, constants, and labels.
 * VARI exercises an undeclared pstring and CSTR/VARC exercise cstrings, whose
 * sizes come from their prefix and terminator respectively.
 * ARRY deliberately falls outside the Step 3 subset.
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

type 'ARRY' {
    array { integer; };
};
