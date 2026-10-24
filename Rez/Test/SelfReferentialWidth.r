/* Self-referential string length (the ppat idiom).
 *
 * The declared width is (ColorTable - PixelData) / 8, and PixelData's size in
 * turn depends on that width, so the equation has no unique solution. Rez used
 * to fall back to the supplied content length.
 *
 * A propagation-based evaluator has no stack, so the cycle simply stalls as
 * unknown and the resource is rejected. This source is currently pinned by the
 * SelfReferentialWidthKnownFailure test; it should compile once cycle-aware
 * evaluation exists.
 */

type 'PPAT' {
PixelData:
    hex string [(ColorTable - PixelData) / 8];
ColorTable:
    integer;
};

resource 'PPAT' (1) { $"0102 0304 0506 0708", 0 };
