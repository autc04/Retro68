#ifndef BINARYOUTPUT_H
#define BINARYOUTPUT_H

#include <string>
#include <vector>

// Small MSB-first bit writer kept for the unit tests. The symbolic compiler
// uses its own BitWriter, which also supports random reads.
class BinaryOutput
{
protected:
    int currentOffset = 0;
    std::vector<unsigned char> data;
    bool verboseFlag = false;

public:
    void reset();

    std::string resourceData();

    void reserve(int nBits) { write(nBits, 0); }
    void write(int nBits, int value);
    int tell() const { return currentOffset; }

    int peek(int bitPos, int size);
};

#endif // BINARYOUTPUT_H
