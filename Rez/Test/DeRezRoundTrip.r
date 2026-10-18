/*
 * Round-trip fixture for DeRez Step 0.
 *
 * Covers:
 *  - ordinary printable resource type and a numeric type code
 *  - resource names with quote/backslash/escaped bytes
 *  - attribute keywords expressed numerically (including reserved bits)
 *  - empty data
 *  - negative resource ID
 */

data 'TEST' (1, "a\0x22b\0x5Cc", 0x20) {
    $"0102 0304 0506 0708 090A 0B0C 0D0E 0F10"
    $"1112 1314 1516 1718"
};

data 0x00010203 (2) {
    $"05"
};

data 0x80000001 (4) {
    $"06"
};

data 'HIGH' (5, "caf\0x8E") {
    $"07"
};

data 'ATTR' (3, 0x81) {
};

data 'NEG ' (-1) {
};
