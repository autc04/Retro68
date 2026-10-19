#include "BinaryOutput.h"

#include <iostream>

void BinaryOutput::reset()
{
    currentOffset = 0;
    data.clear();
}

std::string BinaryOutput::resourceData()
{
    return std::string(data.begin(), data.end());
}

void BinaryOutput::write(int nBits, int value)
{
    if(verboseFlag)
        std::cout << "[" << nBits << " bits] = " << std::hex << value << std::dec << std::endl;

    if(nBits <= 0)
        return;

    unsigned mask = 1u << (nBits - 1);

    for(int i = 0; i < nBits; i++)
    {
        bool bit = (value & mask) != 0;

        if(currentOffset % 8 == 0)
            data.push_back(bit ? 0x80 : 0);
        else if(bit)
            data.back() |= (0x80 >> (currentOffset % 8));
        ++currentOffset;

        mask >>= 1;
    }
}

int BinaryOutput::peek(int bitPos, int size)
{
    unsigned bytePos = bitPos / 8;
    unsigned endBytePos = (bitPos + size - 1) / 8 + 1;

    unsigned bitPosInByte = bitPos % 8;
    unsigned outPos = 32 - size;

    unsigned val = 0;

    for(unsigned i = bytePos; i != endBytePos; ++i)
    {
        unsigned byte = i < data.size() ? data[i] : 0;

        unsigned read = byte << (bitPosInByte + 24);
        val |= (read >> outPos);

        outPos += 8 - bitPosInByte;

        bitPosInByte = 0;
    }

    return val;
}
