/* A declared string length that would require gigabytes of padding must be
 * rejected before any allocation. */
type 'BIGS' { hex string [0x7FFFFFF0]; };

resource 'BIGS' (1) { "" };
