#include "Ndif.h"
#include "Adc.h"
#include "Volume.h"

#include <ResourceFile.h>
#include <BinaryIO.h>

#include <algorithm>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <vector>

/*
    The data fork of an NDIF image contains the volume, split into chunks which
    may be compressed. The 'bcem' resource with ID 128 describes the chunks:

    0x00  word      version: 10 if the image is uncompressed, 11 if it uses ADC
    0x02  word      0
    0x04  64 bytes  volume name, a Pascal string
    0x44  longword  size of the volume, in sectors
    0x48  longword  0 if the image is uncompressed, 0x201 if it uses ADC
    0x50  longword  checksum of the volume, see ndifChecksum. Read/write images
                    don't have one, and use 0.
    0x7C  longword  number of chunks
    0x80            chunks, 12 bytes each:
          3 bytes   first sector
          1 byte    type, see ChunkType
          longword  offset in the data fork
          longword  size in the data fork

    A chunk extends to the first sector of the next one. The last chunk has the
    type kChunkEnd, and starts at the end of the volume.

    The file has the creator 'ddsk', and the type 'rohd' for read-only images or
    'dimg' for read/write images.
*/

namespace
{

const size_t kSectorSize = 512;
const size_t kHeaderSize = 0x80;
const size_t kChunkEntrySize = 12;

enum ChunkType
{
    kChunkZero = 0,
    kChunkRaw = 2,
    kChunkADC = 0x83,
    kChunkEnd = 0xFF
};

struct Chunk
{
    size_t startSector;
    int type;
    size_t offset;
    size_t size;
};

// For error messages about the types that are not supported.
const char *compressionName(int type)
{
    switch(type)
    {
        case 0x80: return " (KenCode)";
        case 0x81: return " (RLE)";
        case 0x82: return " (LZH)";
        default: return "";
    }
}

} // anonymous namespace

uint32_t ndifChecksum(const std::string& volume)
{
    // A CRC that shifts right, but uses the CRC-32 polynomial without
    // reversing its bits. Only the low 28 bits are stored.
    static const std::vector<uint32_t> table = [] {
        std::vector<uint32_t> t(256);
        for(uint32_t i = 0; i < 256; i++)
        {
            uint32_t x = i;
            for(int bit = 0; bit < 8; bit++)
                x = (x & 1) ? (x >> 1) ^ 0x04C11DB7 : x >> 1;
            t[i] = x;
        }
        return t;
    }();

    uint32_t crc = 0xFFFFFFFF;
    for(char c : volume)
        crc = table[(crc ^ (uint8_t) c) & 0xFF] ^ (crc >> 8);
    return crc & 0x0FFFFFFF;
}

std::string readNdif(const ResourceFile& file)
{
    auto p = file.resources.resources.find(ResRef("bcem", 128));
    if(p == file.resources.resources.end())
        throw std::runtime_error("not an NDIF image, or its resource fork is missing "
            "(no 'bcem' resource with ID 128)");

    const std::string& bcemData = p->second.getData();
    if(bcemData.size() < kHeaderSize)
        throw std::runtime_error("the 'bcem' resource is truncated: it has "
            + std::to_string(bcemData.size()) + " bytes, but its header needs "
            + std::to_string(kHeaderSize));

    std::istringstream bcem(bcemData);
    bcem.seekg(0x44);
    size_t sectorCount = (uint32_t) longword(bcem);
    bcem.seekg(0x50);
    uint32_t checksum = longword(bcem);
    bcem.seekg(0x7C);
    size_t chunkCount = (uint32_t) longword(bcem);

    size_t maxChunkCount = (bcemData.size() - kHeaderSize) / kChunkEntrySize;
    if(chunkCount > maxChunkCount)
        throw std::runtime_error("the 'bcem' resource is truncated: it should list "
            + std::to_string(chunkCount) + " chunks, but only has room for "
            + std::to_string(maxChunkCount));

    std::vector<Chunk> chunks;
    for(size_t i = 0; i < chunkCount; i++)
    {
        Chunk chunk;
        uint32_t startAndType = longword(bcem);
        chunk.startSector = startAndType >> 8;
        chunk.type = startAndType & 0xFF;
        chunk.offset = (uint32_t) longword(bcem);
        chunk.size = (uint32_t) longword(bcem);

        size_t previousStart = chunks.empty() ? 0 : chunks.back().startSector;
        if(chunk.startSector < previousStart || chunk.startSector > sectorCount)
            throw std::runtime_error("the chunk list is invalid: chunk " + std::to_string(i)
                + " starts at sector " + std::to_string(chunk.startSector)
                + ", but should be between " + std::to_string(previousStart)
                + " and " + std::to_string(sectorCount));
        chunks.push_back(chunk);

        if(chunk.type == kChunkEnd)
            break;
    }
    if(chunks.empty())
        throw std::runtime_error("the chunk list is empty");
    if(chunks.front().startSector != 0)
        throw std::runtime_error("the first chunk starts at sector "
            + std::to_string(chunks.front().startSector) + " instead of 0");
    if(chunks.back().type != kChunkEnd)
        throw std::runtime_error("the chunk list has no end marker");
    if(chunks.back().startSector != sectorCount)
        throw std::runtime_error("the chunk list ends at sector "
            + std::to_string(chunks.back().startSector) + ", but the volume has "
            + std::to_string(sectorCount) + " sectors");

    std::string volume;
    for(size_t i = 0; i + 1 < chunks.size(); i++)
    {
        const Chunk& chunk = chunks[i];
        size_t expectedSize = (chunks[i+1].startSector - chunk.startSector) * kSectorSize;

        try
        {
            std::string decoded;
            if(chunk.type == kChunkZero)
                decoded.resize(expectedSize);
            else if(chunk.type == kChunkRaw || chunk.type == kChunkADC)
            {
                if(chunk.offset > file.data.size()
                    || chunk.size > file.data.size() - chunk.offset)
                    throw std::runtime_error("needs bytes " + std::to_string(chunk.offset)
                        + " to " + std::to_string(chunk.offset + chunk.size - 1)
                        + " of the data fork, which only has "
                        + std::to_string(file.data.size()));

                decoded = file.data.substr(chunk.offset, chunk.size);
                if(chunk.type == kChunkADC)
                    decoded = decompressADC(decoded, expectedSize);
            }
            else
            {
                std::ostringstream message;
                message << "unsupported compression type 0x" << std::hex << chunk.type
                    << compressionName(chunk.type);
                throw std::runtime_error(message.str());
            }

            if(decoded.size() != expectedSize)
                throw std::runtime_error("contains " + std::to_string(decoded.size())
                    + " bytes of data instead of " + std::to_string(expectedSize));
            volume += decoded;
        }
        catch(const std::runtime_error& e)
        {
            throw std::runtime_error("chunk " + std::to_string(i) + ": " + e.what());
        }
    }

    if(checksum != 0 && ndifChecksum(volume) != checksum)
        std::cerr << "WARNING: checksum mismatch, the image may be damaged.\n";

    return volume;
}

ResourceFile writeNdif(const std::string& volume, bool compress)
{
    // The chunk list has 24 bits for a sector number, but MacBinary and
    // ResourceFile are limited to 2 GB.
    if(volume.empty())
        throw VolumeError("the volume is empty");
    if(volume.size() % kSectorSize != 0)
        throw VolumeError("the volume size, " + std::to_string(volume.size())
            + " bytes, is not a multiple of 512");
    if(volume.size() > 0x7FFFFFFF)
        throw VolumeError("the volume has " + std::to_string(volume.size())
            + " bytes, but the limit is 2 GB");

    const size_t sectorCount = volume.size() / kSectorSize;
    // Don't start a new chunk for just a few empty sectors.
    const size_t minZeroSectors = 8;
    const size_t maxCompressedSectors = 512;

    ResourceFile file;
    std::vector<Chunk> chunks;

    auto addChunk = [&](size_t start, int type, const std::string& data) {
        chunks.push_back({start, type, file.data.size(), data.size()});
        file.data += data;
    };
    auto addRaw = [&](size_t start, size_t end) {
        if(start < end)
            addChunk(start, kChunkRaw,
                volume.substr(start * kSectorSize, (end - start) * kSectorSize));
    };

    // Like Disk Copy, don't compress the volume's header and its backup copy.
    size_t headerEnd = 0;
    size_t backupHeader = sectorCount;
    if(compress && isMacVolume(volume))
    {
        headerEnd = std::min(firstAllocationBlock(volume), sectorCount);
        backupHeader = std::max(headerEnd, sectorCount - 2);
    }

    auto addData = [&](size_t start, size_t end) {
        if(!compress)
        {
            addRaw(start, end);
            return;
        }
        while(start < end)
        {
            size_t next = std::min(end, start + maxCompressedSectors);
            if(start == backupHeader)
            {
                next = start + 1;
                addRaw(start, next);
            }
            else
            {
                if(start < backupHeader)
                    next = std::min(next, backupHeader);

                std::string data = volume.substr(start * kSectorSize, (next - start) * kSectorSize);
                std::string compressed = compressADC(data);
                if(data.find_first_not_of('\0') == std::string::npos)
                    chunks.push_back({start, kChunkZero, 0, 0});
                else if(compressed.size() < data.size())
                    addChunk(start, kChunkADC, compressed);
                else
                    addChunk(start, kChunkRaw, data);
            }
            start = next;
        }
    };

    addRaw(0, headerEnd);
    size_t dataStart = headerEnd;
    for(size_t sector = headerEnd; sector < sectorCount; )
    {
        size_t end = volume.find_first_not_of('\0', sector * kSectorSize);
        end = end == std::string::npos ? sectorCount : end / kSectorSize;
        if(end - sector >= minZeroSectors)
        {
            addData(dataStart, sector);
            chunks.push_back({sector, kChunkZero, 0, 0});
            dataStart = end;
        }
        // The sector at end is not empty.
        sector = end + 1;
    }
    addData(dataStart, sectorCount);
    chunks.push_back({sectorCount, kChunkEnd, file.data.size(), 0});

    std::string name = volumeName(volume);
    std::ostringstream bcem;
    word(bcem, compress ? 11 : 10);
    word(bcem, 0);
    byte(bcem, name.size());
    bcem << name << std::string(63 - name.size(), '\0');
    longword(bcem, sectorCount);
    longword(bcem, compress ? 0x201 : 0);
    longword(bcem, 0);
    longword(bcem, ndifChecksum(volume));
    while(bcem.tellp() < 0x7C)
        byte(bcem, 0);
    longword(bcem, chunks.size());
    for(const Chunk& chunk : chunks)
    {
        longword(bcem, chunk.startSector << 8 | chunk.type);
        longword(bcem, chunk.offset);
        longword(bcem, chunk.size);
    }

    file.type = "rohd";
    file.creator = "ddsk";
    file.resources.addResource(Resource("bcem", 128, bcem.str(), name));
    // The application that the Finder asks for if it can't open the file.
    file.resources.addResource(Resource("STR ", -16396, "\x09" "Disk Copy"));
    return file;
}
