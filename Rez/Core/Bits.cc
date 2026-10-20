#include "Core/Bits.h"

#include <algorithm>
#include <stdexcept>
#include <utility>

bool BitReader::readBits(unsigned nBits, std::uint64_t& value)
{
    if(nBits > 64 || nBits > remaining())
        return false;

    std::uint64_t result = 0;
    for(unsigned i = 0; i < nBits; ++i)
    {
        std::size_t bitPosition = position_ + i;
        unsigned byte = static_cast<unsigned char>(data_[bitPosition / 8]);
        unsigned bit = (byte >> (7 - (bitPosition % 8))) & 1u;
        result = (result << 1) | bit;
    }

    value = result;
    position_ += nBits;
    return true;
}

bool BitReader::peekBits(std::size_t position, unsigned nBits,
                         std::uint64_t& value) const
{
    if(nBits > 64 || position > sizeBits() || nBits > sizeBits() - position)
        return false;

    std::uint64_t result = 0;
    for(unsigned i = 0; i < nBits; ++i)
    {
        std::size_t bitPosition = position + i;
        unsigned byte = static_cast<unsigned char>(data_[bitPosition / 8]);
        unsigned bit = (byte >> (7 - (bitPosition % 8))) & 1u;
        result = (result << 1) | bit;
    }

    value = result;
    return true;
}

bool BitReader::readBytes(std::size_t count, std::string& value)
{
    if(count > remaining() / 8)
        return false;

    std::string result(count, '\0');
    for(std::size_t i = 0; i < count; ++i)
    {
        std::uint64_t byte = 0;
        if(!readBits(8, byte))
            return false;
        result[i] = static_cast<char>(byte);
    }

    value = std::move(result);
    return true;
}

bool BitReader::skip(std::size_t nBits)
{
    if(nBits > remaining())
        return false;
    position_ += nBits;
    return true;
}

bool BitReader::align(unsigned unitBits)
{
    if(unitBits == 0)
        return false;

    std::size_t remainder = position_ % unitBits;
    if(remainder == 0)
        return true;
    return skip(unitBits - remainder);
}

void BitWriter::writeBits(std::uint64_t value, unsigned nBits)
{
    if(nBits == 0)
        return;
    if(nBits > 64)
        throw std::logic_error("bit field wider than 64 bits");

    for(unsigned i = 0; i < nBits; ++i)
    {
        bool bit = ((value >> (nBits - 1 - i)) & 1u) != 0;
        if(bits_ % 8 == 0)
            bytes_.push_back(bit ? 0x80 : 0x00);
        else if(bit)
            bytes_.back() |= static_cast<std::uint8_t>(0x80u >> (bits_ % 8));
        ++bits_;
    }
}

void BitWriter::writeZeroBits(std::size_t nBits)
{
    // Fast path for whole bytes.
    while(nBits >= 8 && bits_ % 8 == 0)
    {
        bytes_.push_back(0);
        bits_ += 8;
        nBits -= 8;
    }
    while(nBits > 0)
    {
        unsigned chunk = static_cast<unsigned>(std::min<std::size_t>(nBits, 64));
        writeBits(0, chunk);
        nBits -= chunk;
    }
}

std::string BitWriter::data() const
{
    return std::string(bytes_.begin(), bytes_.end());
}
