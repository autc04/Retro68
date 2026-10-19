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

#include "Core/Model.h"

namespace rez
{

class BitReader
{
public:
    explicit BitReader(std::string_view data)
        : data_(data)
    {
    }

    std::size_t sizeBits() const { return data_.size() * 8; }
    std::size_t position() const { return position_; }
    std::size_t remaining() const { return sizeBits() - position_; }

    bool readBits(unsigned nBits, std::uint64_t& value);
    bool peekBits(std::size_t position, unsigned nBits,
                  std::uint64_t& value) const;
    bool readBytes(std::size_t count, std::string& value);
    bool skip(std::size_t nBits);
    bool align(unsigned unitBits);

private:
    std::string_view data_;
    std::size_t position_ = 0;
};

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

} // namespace rez

#endif // REZ_CORE_DECOMPILE_H
