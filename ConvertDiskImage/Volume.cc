#include "Volume.h"

#include <cstdint>

// The fields used here are at the same place in HFS and MFS volumes.
static const size_t kHeader = 1024;
static const size_t kFirstBlockOffset = kHeader + 28;
static const size_t kNameOffset = kHeader + 36;
static const size_t kMaxNameLength = 27;

bool isMacVolume(const std::string& volume)
{
    if(volume.size() <= kNameOffset + kMaxNameLength)
        return false;
    std::string signature = volume.substr(kHeader, 2);
    return signature == "BD" || signature == "\xD2\xD7";
}

size_t firstAllocationBlock(const std::string& volume)
{
    return (uint8_t) volume[kFirstBlockOffset] << 8 | (uint8_t) volume[kFirstBlockOffset + 1];
}

std::string volumeName(const std::string& volume)
{
    if(isMacVolume(volume))
    {
        size_t length = (uint8_t) volume[kNameOffset];
        if(length > 0 && length <= kMaxNameLength)
            return volume.substr(kNameOffset + 1, length);
    }
    return "Untitled";
}
