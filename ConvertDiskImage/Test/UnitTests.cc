#define BOOST_TEST_MODULE ConvertDiskImageUnitTests
#define BOOST_TEST_DYN_LINK
#include <boost/test/unit_test.hpp>

#include "Ndif.h"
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
