#ifndef REZ_CORE_DECOMPILE_H
#define REZ_CORE_DECOMPILE_H

#include <cstddef>
#include <string>
#include <string_view>

#include "Core/Model.h"

struct DecodeResult
{
    bool ok = false;
    DataId body = noData;
    std::string error;
};

// Decode one resource against a type definition and verify the result by
// recompiling it. A successful result is byte-identical to the input.
//
// The driver instantiates the schema into a layout tree, creates holes for
// arrays and switches, and then attempts to build the data tree from the
// layout, the forced symbols, and the resource bytes. Any hole, unknown
// position or value, or failed verification means the caller emits a data
// statement instead.
DecodeResult decodeResource(Program& program, const TypeDefinition& type,
                            std::string_view data,
                            std::size_t maxBytes = std::size_t(16) * 1024 * 1024);

#endif // REZ_CORE_DECOMPILE_H
