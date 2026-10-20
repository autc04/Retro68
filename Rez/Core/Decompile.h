#ifndef REZ_CORE_DECOMPILE_H
#define REZ_CORE_DECOMPILE_H

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "Core/Bits.h"
#include "Core/Model.h"

using DeRezLabelKey = std::pair<std::string, std::vector<std::int32_t>>;
using DeRezArrayKey = std::pair<std::string, std::vector<std::int32_t>>;

struct DeRezContext
{
    explicit DeRezContext(Program& program, std::string_view data)
        : program(program), reader(data)
    {
    }

    Program& program;
    BitReader reader;

    std::vector<std::int32_t> path;
    std::map<std::string, std::int32_t> indices;
    std::map<DeRezLabelKey, std::int64_t> labels;
    std::map<DeRezArrayKey, std::optional<std::int64_t>> counts;

    std::string error;
};

struct DecodeResult
{
    bool ok = false;
    DataId body = noData;
    std::string error;
};

// Decode one resource against a type definition and verify the result by
// recompiling it. A successful result is byte-identical to the input.
//
// This entry point is the infrastructure layer for typed DeRez. Individual
// schema constructs are added by the decoder milestone; unsupported
// constructs fail cleanly so the caller can emit a data statement.
DecodeResult decodeResource(Program& program, const TypeDefinition& type,
                            std::string_view data,
                            std::size_t maxBytes = std::size_t(16) * 1024 * 1024);

#endif // REZ_CORE_DECOMPILE_H
