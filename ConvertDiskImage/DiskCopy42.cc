#include "DiskCopy42.h"
#include "Volume.h"

#include <BinaryIO.h>

#include <iostream>
#include <sstream>
#include <stdexcept>

/*
    A Disk Copy 4.2 image is a header, followed by the contents of the disk and
    the sector tags, if any (12 bytes per sector, not used by HFS):

    0x00  64 bytes  disk name, a Pascal string
    0x40  longword  size of the contents
    0x44  longword  size of the tags
    0x48  longword  checksum of the contents, see diskCopy42Checksum
    0x4C  longword  checksum of the tags, 0 if there are none
    0x50  byte      disk encoding, see kDiskTypes
    0x51  byte      format byte, see kDiskTypes
    0x52  word      0x0100
    0x54            contents
*/

namespace
{

const size_t kHeaderSize = 0x54;
const size_t kNameSize = 64;
const int kSignature = 0x0100;

const struct DiskType
{
    size_t size;
    int encoding;
    int formatByte;
} kDiskTypes[] = {
    {400 * 1024, 0, 0x02},
    {800 * 1024, 1, 0x22},
    {720 * 1024, 2, 0x22},
    {1440 * 1024, 3, 0x22}
};

} // anonymous namespace

uint32_t diskCopy42Checksum(const std::string& data)
{
    // Add each word, then rotate the sum right by one bit.
    uint32_t sum = 0;
    for(size_t i = 0; i + 1 < data.size(); i += 2)
    {
        sum += (uint8_t) data[i] << 8 | (uint8_t) data[i+1];
        sum = sum >> 1 | sum << 31;
    }
    return sum;
}

std::string readDiskCopy42(const std::string& image)
{
    if(image.size() < kHeaderSize)
        throw std::runtime_error("not a Disk Copy 4.2 image: it has "
            + std::to_string(image.size()) + " bytes, but the header needs "
            + std::to_string(kHeaderSize));

    std::istringstream header(image.substr(0, kHeaderSize));
    size_t nameLength = byte(header);
    header.seekg(0x40);
    size_t dataSize = (uint32_t) longword(header);
    size_t tagSize = (uint32_t) longword(header);
    uint32_t checksum = longword(header);
    header.seekg(0x52);
    if(word(header) != kSignature || nameLength >= kNameSize)
        throw std::runtime_error("not a Disk Copy 4.2 image (no valid header)");

    if(dataSize == 0)
        throw std::runtime_error("the disk size in the header is 0");
    if(dataSize % 512 != 0)
        throw std::runtime_error("the disk size in the header is invalid: "
            + std::to_string(dataSize) + " bytes is not a multiple of 512");
    size_t available = image.size() - kHeaderSize;
    if(dataSize > available || tagSize > available - dataSize)
        throw std::runtime_error("the image is truncated: it should have "
            + std::to_string((uint64_t) kHeaderSize + dataSize + tagSize)
            + " bytes, but only has " + std::to_string(image.size()));

    std::string volume = image.substr(kHeaderSize, dataSize);
    if(diskCopy42Checksum(volume) != checksum)
        std::cerr << "WARNING: checksum mismatch, the image may be damaged.\n";
    return volume;
}

std::string writeDiskCopy42(const std::string& volume)
{
    for(const DiskType& type : kDiskTypes)
    {
        if(type.size != volume.size())
            continue;

        std::string name = volumeName(volume);
        std::ostringstream image;
        byte(image, name.size());
        image << name << std::string(kNameSize - 1 - name.size(), '\0');
        longword(image, volume.size());
        longword(image, 0);
        longword(image, diskCopy42Checksum(volume));
        longword(image, 0);
        byte(image, type.encoding);
        byte(image, type.formatByte);
        word(image, kSignature);
        image << volume;
        return image.str();
    }

    std::string size = volume.size() % 1024 == 0
        ? std::to_string(volume.size() / 1024) + " KB"
        : std::to_string(volume.size()) + " bytes";
    throw VolumeError("can't write a volume of " + size
        + " as Disk Copy 4.2, which only supports 400, 720, 800 and 1440 KB");
}
