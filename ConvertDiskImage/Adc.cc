#include "Adc.h"

#include <cstdint>
#include <stdexcept>

/*
    ADC data is a sequence of these commands:

    1nnnnnnn                    n + 1 literal bytes follow
    00nnnndd dddddddd           copy n + 3 bytes from d + 1 bytes back
    01nnnnnn dddddddd dddddddd  copy n + 4 bytes from d + 1 bytes back

    A copy may overlap its own output, which repeats the last d + 1 bytes.
*/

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
