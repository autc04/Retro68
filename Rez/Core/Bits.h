#ifndef REZ_CORE_BITS_H
#define REZ_CORE_BITS_H

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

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

class BitWriter
{
public:
    void writeBits(std::uint64_t value, unsigned nBits);
    void writeZeroBits(std::size_t nBits);

    std::size_t sizeBits() const { return bits_; }
    std::string data() const;

private:
    std::vector<std::uint8_t> bytes_;
    std::size_t bits_ = 0;
};

#endif // REZ_CORE_BITS_H
