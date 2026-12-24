#include "Adc.h"

#include <algorithm>
#include <cstdint>
#include <stdexcept>
#include <vector>

/*
    ADC data is a sequence of these commands:

    1nnnnnnn                    n + 1 literal bytes follow
    00nnnndd dddddddd           copy n + 3 bytes from d + 1 bytes back
    01nnnnnn dddddddd dddddddd  copy n + 4 bytes from d + 1 bytes back

    A copy may overlap its own output, which repeats the last d + 1 bytes.
*/

namespace
{

const size_t kMaxLiteral = 128;
const size_t kMinShortLength = 3, kMaxShortLength = 18, kMaxShortDistance = 1024;
const size_t kMinLongLength = 4, kMaxLongLength = 67, kMaxLongDistance = 65536;

const size_t kNone = SIZE_MAX;
const int kMaxAttempts = 64;

struct Match
{
    size_t length = 0;
    size_t distance = 0;
    size_t saved = 0;   // compared to using literals
};

// Finds earlier copies of the data at a position, using chains of the previous
// positions where the next three bytes have the same hash.
class MatchFinder
{
    const std::string& data;
    std::vector<size_t> latest;     // by hash
    std::vector<size_t> previous;   // by position

    size_t hash(size_t pos) const
    {
        uint32_t x = (uint8_t) data[pos] << 16 | (uint8_t) data[pos+1] << 8 | (uint8_t) data[pos+2];
        return (x * 2654435761u) >> 16;
    }

public:
    explicit MatchFinder(const std::string& data)
        : data(data), latest(0x10000, kNone), previous(data.size(), kNone)
    {
    }

    // Must be called for every position, in order.
    void add(size_t pos)
    {
        if(pos + kMinShortLength > data.size())
            return;
        size_t& entry = latest[hash(pos)];
        previous[pos] = entry;
        entry = pos;
    }

    // The best match for pos among the positions added so far.
    Match find(size_t pos) const
    {
        Match best;
        if(pos + kMinShortLength > data.size())
            return best;

        size_t maxLength = std::min(kMaxLongLength, data.size() - pos);
        int attempts = kMaxAttempts;
        for(size_t p = latest[hash(pos)];
            p != kNone && pos - p <= kMaxLongDistance && attempts > 0;
            p = previous[p], attempts--)
        {
            size_t length = 0;
            while(length < maxLength && data[p + length] == data[pos + length])
                length++;

            size_t distance = pos - p;
            if(distance <= kMaxShortDistance && length >= kMinShortLength)
            {
                size_t shortLength = std::min(length, kMaxShortLength);
                if(shortLength - 2 > best.saved)
                    best = {shortLength, distance, shortLength - 2};
            }
            if(length >= kMinLongLength && length - 3 > best.saved)
                best = {length, distance, length - 3};

            if(length == maxLength)
                break;
        }
        return best;
    }
};

} // anonymous namespace

std::string compressADC(const std::string& in)
{
    std::string out;
    MatchFinder finder(in);
    size_t literalStart = 0;

    auto writeLiterals = [&](size_t end) {
        while(literalStart < end)
        {
            size_t n = std::min(kMaxLiteral, end - literalStart);
            out.push_back(0x80 | (n - 1));
            out.append(in, literalStart, n);
            literalStart += n;
        }
    };

    size_t pos = 0;
    while(pos < in.size())
    {
        Match match = finder.find(pos);
        finder.add(pos);

        // Use a literal if there is no match, or a better one starts right after.
        if(match.saved == 0 || finder.find(pos + 1).saved > match.saved)
        {
            pos++;
            continue;
        }

        writeLiterals(pos);
        size_t d = match.distance - 1;
        if(match.length <= kMaxShortLength && match.distance <= kMaxShortDistance)
            out.push_back((match.length - kMinShortLength) << 2 | d >> 8);
        else
        {
            out.push_back(0x40 | (match.length - kMinLongLength));
            out.push_back(d >> 8);
        }
        out.push_back(d & 0xFF);

        for(size_t i = 1; i < match.length; i++)
            finder.add(pos + i);
        pos += match.length;
        literalStart = pos;
    }
    writeLiterals(pos);

    return out;
}

std::string decompressADC(const std::string& in, size_t outSize)
{
    std::string out;
    out.reserve(outSize);
    size_t pos = 0;

    const char *truncated = "the ADC data ends in the middle of a command";
    auto nextByte = [&]() -> size_t {
        if(pos >= in.size())
            throw std::runtime_error(truncated);
        return (uint8_t) in[pos++];
    };

    while(pos < in.size())
    {
        size_t cmd = nextByte();
        if(cmd & 0x80)
        {
            size_t n = (cmd & 0x7F) + 1;
            if(n > in.size() - pos)
                throw std::runtime_error(truncated);
            out.append(in, pos, n);
            pos += n;
        }
        else
        {
            size_t n, distance;
            if(cmd & 0x40)
            {
                n = (cmd & 0x3F) + 4;
                distance = nextByte() << 8;
                distance |= nextByte();
            }
            else
            {
                n = ((cmd & 0x3C) >> 2) + 3;
                distance = ((cmd & 3) << 8) | nextByte();
            }
            ++distance;

            if(distance > out.size())
                throw std::runtime_error("the ADC data refers to " + std::to_string(distance)
                    + " bytes back, but only " + std::to_string(out.size())
                    + " were decompressed so far");

            // The source may overlap the bytes being appended.
            while(n--)
                out.push_back(out[out.size() - distance]);
        }

        if(out.size() > outSize)
            throw std::runtime_error("the ADC data decompresses to more than the expected "
                + std::to_string(outSize) + " bytes");
    }

    return out;
}
