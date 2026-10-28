#ifndef REZ_CORE_DECOMPILE_H
#define REZ_CORE_DECOMPILE_H

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>

#include "Core/Model.h"

// Where a decoded resource differs from the bytes it was decoded from. The
// decoder only records this for diagnostics: a mismatch is a whole-resource
// fallback, not something the search can backtrack over.
struct DecodeMismatch
{
    std::size_t offset = 0;        // first differing byte
    unsigned bit = 0;              // first differing bit in it, 0 = most significant
    std::size_t expectedSize = 0;  // size of the recompiled resource
    std::size_t actualSize = 0;    // size of the input resource
    std::string expected;          // recompiled bytes from `offset`, bounded
    std::string actual;            // input bytes from `offset`, bounded
};

struct DecodeResult
{
    bool ok = false;
    // The best-effort decoded tree. Valid whenever one was built, including
    // when verification afterwards failed, so diagnostics can show it.
    DataId body = noData;
    std::string error;
    // Where the failing operation lives, when the failure came from evaluation.
    // Empty for failures that have no source location.
    yy::location location;
    std::optional<DecodeMismatch> mismatch;
};

// Decode one resource against a type definition and verify the result by
// recompiling it. A successful result is byte-identical to the input.
//
// The driver instantiates the schema into a layout tree, creates holes for
// arrays and switches, and then attempts to build the data tree from the
// layout, the forced symbols, and the resource bytes. Any hole, unknown
// position or value, or failed verification means the caller emits a data
// statement instead.
//
// With `assumeByteAlignedEnd` the implicit trailing `align byte` is not added:
// the declared fields are taken to end exactly at the resource end. That makes
// a schema whose last field has no size equation of its own decodable without
// reversing the alignment, at the price of rejecting trailing padding bytes.
DecodeResult decodeResource(Program& program, const TypeDefinition& type,
                            std::string_view data,
                            bool assumeByteAlignedEnd = false);

#endif // REZ_CORE_DECOMPILE_H
