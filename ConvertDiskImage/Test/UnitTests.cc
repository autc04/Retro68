#define BOOST_TEST_MODULE ConvertDiskImageUnitTests
#define BOOST_TEST_DYN_LINK
#include <boost/test/unit_test.hpp>

#include "Adc.h"
#include "DiskCopy42.h"
#include "Ndif.h"
#include "Volume.h"
#include <ResourceFile.h>
#include <BinaryIO.h>

#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

using std::string;

struct TestChunk
{
    int startSector, type, offset, size;
};

static ResourceFile makeNdif(int sectorCount, uint32_t checksum,
    const std::vector<TestChunk>& chunks, const string& data)
{
    std::ostringstream bcem;
    word(bcem, 11);
    word(bcem, 0);
    for(int i = 0; i < 64; i++)
        byte(bcem, 0);
    longword(bcem, sectorCount);
    longword(bcem, 0x201);
    longword(bcem, 0);
    longword(bcem, checksum);
    for(int i = 0; i < 10; i++)
        longword(bcem, 0);
    longword(bcem, chunks.size());
    for(auto& c : chunks)
    {
        longword(bcem, c.startSector << 8 | c.type);
        longword(bcem, c.offset);
        longword(bcem, c.size);
    }

    ResourceFile file;
    file.data = data;
    file.resources.addResource(Resource("bcem", 128, bcem.str()));
    return file;
}

static ResourceFile makeADC(const string& compressed)
{
    return makeNdif(1, 0, {{0, 0x83, 0, (int) compressed.size()}, {1, 0xFF, 0, 0}}, compressed);
}

template<typename F>
static void checkThrows(F f, const string& message)
{
    BOOST_CHECK_EXCEPTION(f(), std::runtime_error,
        [&](const std::runtime_error& e) {
            BOOST_TEST_MESSAGE(e.what());
            return string(e.what()).find(message) != string::npos;
        });
}

static void checkError(const ResourceFile& file, const string& message)
{
    checkThrows([&] { readNdif(file); }, message);
}

// Collects what is written to stderr.
struct CaptureStderr
{
    std::ostringstream text;
    std::streambuf *saved;
    CaptureStderr() : saved(std::cerr.rdbuf(text.rdbuf())) {}
    ~CaptureStderr() { std::cerr.rdbuf(saved); }
};

BOOST_AUTO_TEST_CASE(checksum)
{
    // Standard check input, calculated with a separate bitwise implementation.
    BOOST_CHECK_EQUAL(ndifChecksum(""), 0x0FFFFFFFu);
    BOOST_CHECK_EQUAL(ndifChecksum("123456789"), 0x03B0D416u);
}

BOOST_AUTO_TEST_CASE(allChunkTypes)
{
    string raw(512, 'r');
    // One literal, then copies of the previous byte: 7 * 67 + 3 * 14 = 511 bytes,
    // using both the long and the short form.
    string adc("\x80" "a", 2);
    for(int i = 0; i < 7; i++)
        adc += string("\x7F\x00\x00", 3);
    for(int i = 0; i < 3; i++)
        adc += string("\x2C\x00", 2);
    string expected = raw + string(1024, '\0') + string(512, 'a');

    ResourceFile file = makeNdif(4, ndifChecksum(expected),
        {{0, 2, 0, 512}, {1, 0, 0, 0}, {3, 0x83, 512, (int) adc.size()}, {4, 0xFF, 0, 0}},
        raw + adc);

    CaptureStderr err;
    BOOST_CHECK(readNdif(file) == expected);
    BOOST_CHECK_EQUAL(err.text.str(), "");
}

BOOST_AUTO_TEST_CASE(checksumMismatchIsAWarning)
{
    CaptureStderr err;
    BOOST_CHECK(readNdif(makeNdif(1, 1, {{0, 0, 0, 0}, {1, 0xFF, 0, 0}}, ""))
        == string(512, '\0'));
    BOOST_CHECK(err.text.str().find("checksum mismatch") != string::npos);
}

BOOST_AUTO_TEST_CASE(readWriteImagesHaveNoChecksum)
{
    CaptureStderr err;
    string volume(1024, 'x');
    BOOST_CHECK(readNdif(makeNdif(2, 0, {{0, 2, 0, 1024}, {2, 0xFF, 1024, 0}}, volume))
        == volume);
    BOOST_CHECK_EQUAL(err.text.str(), "");
}

BOOST_AUTO_TEST_CASE(notNdif)
{
    checkError(ResourceFile(), "not an NDIF image, or its resource fork is missing");
}

BOOST_AUTO_TEST_CASE(truncatedBcem)
{
    ResourceFile file;
    file.resources.addResource(Resource("bcem", 128, string(20, '\0')));
    checkError(file, "it has 20 bytes, but its header needs 128");

    string bcem = makeNdif(1, 0, {{0, 0, 0, 0}, {1, 0xFF, 0, 0}}, "")
        .resources.resources[ResRef("bcem", 128)].getData();
    file.resources.addResource(Resource("bcem", 128, bcem.substr(0, bcem.size() - 1)));
    checkError(file, "it should list 2 chunks, but only has room for 1");
}

BOOST_AUTO_TEST_CASE(badChunkList)
{
    checkError(makeNdif(1, 0, {}, ""), "list is empty");
    checkError(makeNdif(1, 0, {{0, 0, 0, 0}}, ""), "no end marker");
    checkError(makeNdif(2, 0, {{0, 0, 0, 0}, {1, 0xFF, 0, 0}}, ""),
        "ends at sector 1, but the volume has 2 sectors");
    checkError(makeNdif(2, 0, {{1, 0, 0, 0}, {2, 0xFF, 0, 0}}, ""),
        "first chunk starts at sector 1 instead of 0");
    checkError(makeNdif(1, 0, {{0, 0, 0, 0}, {2, 0xFF, 0, 0}}, ""),
        "chunk 1 starts at sector 2, but should be between 0 and 1");
    checkError(makeNdif(2, 0, {{0, 0, 0, 0}, {2, 0, 0, 0}, {1, 0xFF, 0, 0}}, ""),
        "chunk 2 starts at sector 1, but should be between 2 and 2");
}

BOOST_AUTO_TEST_CASE(badChunks)
{
    checkError(makeNdif(1, 0, {{0, 0x80, 0, 0}, {1, 0xFF, 0, 0}}, ""),
        "chunk 0: unsupported compression type 0x80 (KenCode)");
    checkError(makeNdif(1, 0, {{0, 2, 1, 512}, {1, 0xFF, 0, 0}}, string(512, 'x')),
        "chunk 0: needs bytes 1 to 512 of the data fork, which only has 512");
    checkError(makeNdif(1, 0, {{0, 2, -1, 512}, {1, 0xFF, 0, 0}}, string(512, 'x')),
        "chunk 0: needs bytes 4294967295 to 4294967806 of the data fork");
    checkError(makeNdif(1, 0, {{0, 2, 0, 511}, {1, 0xFF, 0, 0}}, string(512, 'x')),
        "contains 511 bytes of data instead of 512");
}

BOOST_AUTO_TEST_CASE(badADC)
{
    checkError(makeADC("\x81" "a"), "middle of a command");
    checkError(makeADC("\x80" "a\x40"), "middle of a command");
    checkError(makeADC(string("\x00\x00", 2)),
        "refers to 1 bytes back, but only 0 were");
    checkError(makeADC(string("\x80" "a\x00\x01", 4)),
        "refers to 2 bytes back, but only 1 were");
    checkError(makeADC("\x80" "a"), "contains 1 bytes of data instead of 512");

    string tooLong;
    for(int i = 0; i < 5; i++)
        tooLong += "\xFF" + string(128, 'x');
    checkError(makeADC(tooLong), "more than the expected 512 bytes");
}

// A volume with just enough of an HFS header to have a name.
static string makeVolume(size_t size, const string& name)
{
    string volume(size, '\0');
    volume.replace(1024, 2, "BD");
    volume[1024 + 36] = name.size();
    volume.replace(1024 + 37, name.size(), name);
    volume[size - 1] = 'x';
    return volume;
}

BOOST_AUTO_TEST_CASE(diskCopy42ChecksumAlgorithm)
{
    BOOST_CHECK_EQUAL(diskCopy42Checksum(""), 0u);
    // (0 + 0x0001) rotated: 0x80000000, (0x80000000 + 0x0203) rotated: 0xC0000101
    BOOST_CHECK_EQUAL(diskCopy42Checksum(string("\0\1\2\3", 4)), 0xC0000101u);
}

BOOST_AUTO_TEST_CASE(diskCopy42RoundTrip)
{
    struct { size_t size; int encoding, format; } disks[] = {
        {400 * 1024, 0, 0x02},
        {800 * 1024, 1, 0x22},
        {720 * 1024, 2, 0x22},
        {1440 * 1024, 3, 0x22}
    };
    for(auto& disk : disks)
    {
        string volume = makeVolume(disk.size, "My Disk");
        string image = writeDiskCopy42(volume);

        BOOST_CHECK_EQUAL(image.size(), 84 + disk.size);
        BOOST_CHECK_EQUAL(image.substr(0, 9), string("\7My Disk\0", 9));
        BOOST_CHECK_EQUAL((int) image[0x50], disk.encoding);
        BOOST_CHECK_EQUAL((int) image[0x51], disk.format);
        BOOST_CHECK_EQUAL(image.substr(0x52, 2), string("\1\0", 2));

        CaptureStderr err;
        BOOST_CHECK(readDiskCopy42(image) == volume);
        BOOST_CHECK_EQUAL(err.text.str(), "");
    }
}

BOOST_AUTO_TEST_CASE(diskCopy42VolumeWithoutName)
{
    string untitled("\x8Untitled\0", 10);
    string volume(800 * 1024, '\0');
    BOOST_CHECK_EQUAL(writeDiskCopy42(volume).substr(0, 10), untitled);

    // Longer than a volume name can be
    volume = makeVolume(800 * 1024, string(28, 'x'));
    BOOST_CHECK_EQUAL(writeDiskCopy42(volume).substr(0, 10), untitled);
}

BOOST_AUTO_TEST_CASE(diskCopy42UnsupportedSize)
{
    checkThrows([] { writeDiskCopy42(""); }, "a volume of 0 KB");
    checkThrows([] { writeDiskCopy42(string(1000, 'x')); }, "a volume of 1000 bytes");
    checkThrows([] { writeDiskCopy42(string(1600 * 1024, 'x')); }, "a volume of 1600 KB");
    BOOST_CHECK_THROW(writeDiskCopy42(""), VolumeError);
}

BOOST_AUTO_TEST_CASE(diskCopy42Tags)
{
    // Tags follow the data, and are not part of the volume.
    string volume = makeVolume(400 * 1024, "Tags");
    string image = writeDiskCopy42(volume);
    image.replace(0x44, 4, string("\0\0\x25\x80", 4));   // 800 * 12
    checkThrows([&] { readDiskCopy42(image); }, "should have 419284 bytes, but only has 409684");
    BOOST_CHECK(readDiskCopy42(image + string(800 * 12, 't')) == volume);
}

BOOST_AUTO_TEST_CASE(diskCopy42BadImages)
{
    string image = writeDiskCopy42(makeVolume(400 * 1024, "Bad"));

    checkThrows([] { readDiskCopy42(""); }, "it has 0 bytes, but the header needs 84");
    checkThrows([&] { readDiskCopy42(image.substr(0, 83)); }, "it has 83 bytes, but the header needs 84");
    checkThrows([] { readDiskCopy42(string(1000, '\0')); }, "no valid header");
    checkThrows([&] { readDiskCopy42(image.substr(0, image.size() - 1)); },
        "should have 409684 bytes, but only has 409683");

    string badSize = image;
    badSize[0x43] = 1;
    checkThrows([&] { readDiskCopy42(badSize); }, "409601 bytes is not a multiple of 512");
    badSize.replace(0x40, 4, string(4, '\0'));
    checkThrows([&] { readDiskCopy42(badSize); }, "header is 0");
    badSize.replace(0x40, 4, "\xFF\xFF\xFE" + string(1, '\0'));
    checkThrows([&] { readDiskCopy42(badSize); }, "truncated");

    CaptureStderr err;
    image[84 + 5000] ^= 1;
    readDiskCopy42(image);
    BOOST_CHECK(err.text.str().find("checksum mismatch") != string::npos);
}

// Can't be compressed, and is the same every time.
static string pseudoRandom(size_t size)
{
    string s;
    uint32_t x = 1;
    while(s.size() < size)
    {
        x = x * 1664525 + 1013904223;
        s.push_back(x >> 24);
    }
    return s;
}

BOOST_AUTO_TEST_CASE(ndifLayout)
{
    // Used: sectors 0-3, 10 and 30. The gap from 4 to 9 is too short for a chunk.
    string volume(40 * 512, '\0');
    volume.replace(0, 4 * 512, makeVolume(4 * 512, "Layout"));
    volume[0] = 'x';
    volume[10 * 512 + 511] = 'y';
    volume[30 * 512] = 'z';

    ResourceFile file = writeNdif(volume, false);
    BOOST_CHECK_EQUAL((string) file.type, "rohd");
    BOOST_CHECK_EQUAL((string) file.creator, "ddsk");
    BOOST_CHECK_EQUAL(file.data.size(), 12 * 512);
    BOOST_CHECK(file.data == volume.substr(0, 11 * 512) + volume.substr(30 * 512, 512));

    const Resource& res = file.resources.resources[ResRef("bcem", 128)];
    BOOST_CHECK_EQUAL(res.getName(), "Layout");
    std::istringstream bcem(res.getData());
    BOOST_CHECK_EQUAL(longword(bcem), 0x000A0000);
    BOOST_CHECK_EQUAL(res.getData().substr(4, 8), string("\6Layout\0", 8));
    std::vector<int> expected {
        40, 0, 0, (int) ndifChecksum(volume), 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
        5,
        0 << 8 | 2,     0,        11 * 512,
        11 << 8 | 0,    0,        0,
        30 << 8 | 2,    11 * 512, 512,
        31 << 8 | 0,    0,        0,
        40 << 8 | 0xFF, 12 * 512, 0
    };
    bcem.seekg(0x44);
    BOOST_CHECK_EQUAL(res.getData().size(), 0x44 + expected.size() * 4);
    for(int x : expected)
        BOOST_CHECK_EQUAL(longword(bcem), x);
}

BOOST_AUTO_TEST_CASE(ndifRoundTrip)
{
    std::vector<string> volumes {
        string(512, '\0'),
        string(512, 'x'),
        string(100 * 512, '\0'),
        string(100 * 512, 'x'),
        string(8 * 512, '\0') + string(512, 'x'),
        string(512, 'x') + string(7 * 512, '\0'),
        string(512, 'x') + string(8 * 512, '\0'),
        makeVolume(1600 * 1024, "Round Trip")
    };
    volumes.push_back(volumes.back() + pseudoRandom(700 * 512));
    for(auto& volume : volumes) for(bool compress : {false, true})
    {
        // Go through MacBinary as well, to include the resource fork.
        std::stringstream macbin;
        BOOST_CHECK(writeNdif(volume, compress).write(macbin, ResourceFile::Format::macbin));
        ResourceFile file;
        BOOST_CHECK(file.read(macbin, ResourceFile::Format::macbin));

        CaptureStderr err;
        BOOST_CHECK(readNdif(file) == volume);
        BOOST_CHECK_EQUAL(err.text.str(), "");
    }
}

BOOST_AUTO_TEST_CASE(ndifUnsupportedSize)
{
    checkThrows([] { writeNdif("", false); }, "volume is empty");
    checkThrows([] { writeNdif(string(513, 'x'), true); },
        "513 bytes, is not a multiple of 512");
}

static void checkADC(const string& data)
{
    string compressed = compressADC(data);
    BOOST_CHECK(decompressADC(compressed, data.size()) == data);
    // At worst, there is one extra byte for every 128 literals.
    BOOST_CHECK_LE(compressed.size(), data.size() + (data.size() + 127) / 128);
}

BOOST_AUTO_TEST_CASE(compressADCCommands)
{
    BOOST_CHECK_EQUAL(compressADC(""), "");
    BOOST_CHECK_EQUAL(compressADC("abc"), "\x82" "abc");
    // Short, with the shortest length
    BOOST_CHECK_EQUAL(compressADC("abcabc"), string("\x82" "abc\x00\x02", 6));
    // Overlapping, with the longest length of the short and the long command
    BOOST_CHECK_EQUAL(compressADC(string(1 + 18, 'a')), string("\x80" "a\x3C\x00", 4));
    BOOST_CHECK_EQUAL(compressADC(string(1 + 67, 'a')), string("\x80" "a\x7F\x00\x00", 5));
}

BOOST_AUTO_TEST_CASE(compressADCRoundTrip)
{
    for(size_t size = 0; size < 300; size++)
    {
        checkADC(string(size, 'a'));
        checkADC(pseudoRandom(size));
    }

    // A match at the maximum distances, and right before and after them
    string random = pseudoRandom(70000);
    for(size_t distance : {1023, 1024, 1025, 65535, 65536, 65537})
        for(size_t length : {3, 4, 17, 18, 19, 66, 67, 68, 200})
            checkADC(random.substr(0, distance) + random.substr(0, length));

    // Few different bytes, so there are many matches of all lengths
    string mixed = pseudoRandom(256 * 1024);
    for(size_t i = 0; i < mixed.size(); i++)
        mixed[i] = i % 5000 < 1000 ? mixed[i] : mixed[i] & 1;
    checkADC(mixed);
    BOOST_CHECK_LT(compressADC(mixed).size(), mixed.size() / 2);
}

BOOST_AUTO_TEST_CASE(ndifCompressedLayout)
{
    // The first allocation block is 5. There is compressible data in sectors
    // 5 to 1023, and random data in sectors 1040 to 1049.
    const int sectors = 1600;
    string volume = makeVolume(sectors * 512, "Compressed");
    volume[1024 + 29] = 5;
    volume[volume.size() - 1] = 0;
    volume.replace((sectors - 2) * 512, 2, "BD");
    for(size_t i = 5 * 512; i < 1024 * 512; i++)
        volume[i] = 'a' + i / 512 % 7;
    volume.replace(1040 * 512, 10 * 512, pseudoRandom(10 * 512));

    ResourceFile file = writeNdif(volume, true);
    std::istringstream bcem(file.resources.resources[ResRef("bcem", 128)].getData());
    BOOST_CHECK_EQUAL(longword(bcem), 0x000B0000);
    bcem.seekg(0x44);
    BOOST_CHECK_EQUAL(longword(bcem), sectors);
    BOOST_CHECK_EQUAL(longword(bcem), 0x201);
    bcem.seekg(0x50);
    BOOST_CHECK_EQUAL(longword(bcem), (int) ndifChecksum(volume));
    bcem.seekg(0x7C);

    std::vector<std::pair<int, int>> expected {
        {0, 2}, {5, 0x83}, {517, 0x83}, {1024, 0}, {1040, 2}, {1050, 0},
        {sectors - 2, 2}, {sectors - 1, 0}, {sectors, 0xFF}
    };
    BOOST_REQUIRE_EQUAL(longword(bcem), expected.size());
    int offset = 0;
    for(auto& x : expected)
    {
        int startAndType = longword(bcem);
        BOOST_CHECK_EQUAL(startAndType >> 8, x.first);
        BOOST_CHECK_EQUAL(startAndType & 0xFF, x.second);
        int chunkOffset = longword(bcem);
        BOOST_CHECK_EQUAL(chunkOffset, x.second == 0 ? 0 : offset);
        offset += longword(bcem);
    }
    BOOST_CHECK_EQUAL(offset, file.data.size());

    CaptureStderr err;
    BOOST_CHECK(readNdif(file) == volume);
    BOOST_CHECK_EQUAL(err.text.str(), "");
}
