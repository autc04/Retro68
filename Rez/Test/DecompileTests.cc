#define BOOST_TEST_MODULE DecompileTests
#define BOOST_TEST_DYN_LINK
#define BOOST_TEST_MAIN
#include <boost/test/unit_test.hpp>

#include <string>
#include <string_view>

#include "Core/Bits.h"
#include "Core/Decompile.h"
#include "Diagnostic.h"
#include "Format.h"
#include "ResourceFork.h"
#include "RezLexer.h"
#include "RezParser.generated.hh"
#include "RezWorld.h"
#include "ResType.h"
#include "TypeSpec.h"

namespace
{

void parse(RezWorld& world, const std::string& source)
{
    RezLexer lexer(world, "test", source);
    RezParser parser(lexer, world);
    parser.parse();
    BOOST_REQUIRE(!world.hadErrors);
}

const TypeDefinition& typeDefinition(RezWorld& world, const char *type)
{
    auto it = world.getProgram().types.find(TypeSpec(ResType(type)));
    BOOST_REQUIRE(it != world.getProgram().types.end());
    return it->second;
}

std::int32_t firstIntValue(RezWorld& world, const DecodeResult& result)
{
    const DataCompound& compound = world.getProgram().data[result.body];
    BOOST_REQUIRE_EQUAL(compound.tokens.size(), 1u);
    const Expr& expr = world.getProgram().exprs[compound.tokens[0].item.expr];
    BOOST_REQUIRE(expr.kind == ExprKind::IntLit);
    return expr.intValue;
}

} // namespace

BOOST_AUTO_TEST_SUITE(DecompileSuite)

BOOST_AUTO_TEST_CASE(bitReader)
{
    BitReader reader(std::string_view("\xA5\x0F", 2));
    std::uint64_t value = 0;

    BOOST_REQUIRE(reader.readBits(4, value));
    BOOST_CHECK_EQUAL(value, 0xA);
    BOOST_CHECK_EQUAL(reader.position(), 4);

    BOOST_REQUIRE(reader.readBits(8, value));
    BOOST_CHECK_EQUAL(value, 0x50);
    BOOST_CHECK_EQUAL(reader.position(), 12);

    BOOST_REQUIRE(reader.peekBits(0, 4, value));
    BOOST_CHECK_EQUAL(value, 0xA);
    BOOST_CHECK_EQUAL(reader.position(), 12);
}

BOOST_AUTO_TEST_CASE(decodeInteger)
{
    RezWorld world;
    parse(world, "type 'TEST' { integer; };");

    std::string data("\x12\x34", 2);
    DecodeResult result = decodeResource(
        world.getProgram(), typeDefinition(world, "TEST"), data);

    BOOST_REQUIRE(result.ok);
    BOOST_REQUIRE(result.body.valid());
}

BOOST_AUTO_TEST_CASE(decodeChar)
{
    RezWorld world;
    parse(world, "type 'CHR ' { char; };");

    std::string data("A", 1);
    DecodeResult result = decodeResource(
        world.getProgram(), typeDefinition(world, "CHR "), data);

    BOOST_REQUIRE(result.ok);
}

BOOST_AUTO_TEST_CASE(decodeConstantField)
{
    RezWorld world;
    parse(world, "type 'CNST' { integer = 5; };");

    std::string data("\x00\x05", 2);
    DecodeResult result = decodeResource(
        world.getProgram(), typeDefinition(world, "CNST"), data);

    BOOST_REQUIRE(result.ok);
}

BOOST_AUTO_TEST_CASE(decodeFillAndAlignment)
{
    RezWorld fillWorld;
    parse(fillWorld, "type 'FILL' { fill byte[2]; integer; };");
    std::string fillData("\x00\x00\x12\x34", 4);
    BOOST_CHECK(decodeResource(fillWorld.getProgram(),
                                    typeDefinition(fillWorld, "FILL"),
                                    fillData).ok);

    RezWorld alignWorld;
    parse(alignWorld, "type 'ALGN' { byte; align word; integer; };");
    std::string alignData("\x01\x00\x12\x34", 4);
    BOOST_CHECK(decodeResource(alignWorld.getProgram(),
                                    typeDefinition(alignWorld, "ALGN"),
                                    alignData).ok);
}

BOOST_AUTO_TEST_CASE(rejectsTrailingBytes)
{
    RezWorld world;
    parse(world, "type 'TEST' { integer; };");

    std::string data("\x12\x34\x56", 3);
    DecodeResult result = decodeResource(
        world.getProgram(), typeDefinition(world, "TEST"), data);

    BOOST_CHECK(!result.ok);
    // The implicit trailing `align byte` ends where the resource ends, so a
    // resource with extra bytes contradicts the padding relation.
    BOOST_CHECK(result.error.find("contradiction") != std::string::npos);
}

BOOST_AUTO_TEST_CASE(decodePointAndRect)
{
    RezWorld pointWorld;
    parse(pointWorld, "type 'PONT' { point; };");

    std::string pointData("\x00\x0A\x00\x14", 4);
    BOOST_CHECK(decodeResource(pointWorld.getProgram(),
                               typeDefinition(pointWorld, "PONT"),
                               pointData).ok);

    RezWorld rectWorld;
    parse(rectWorld, "type 'RECT' { rect; };");

    std::string rectData("\x00\x01\x00\x02\x00\x03\x00\x04", 8);
    BOOST_CHECK(decodeResource(rectWorld.getProgram(),
                               typeDefinition(rectWorld, "RECT"),
                               rectData).ok);
}

BOOST_AUTO_TEST_CASE(decodeNamedValue)
{
    RezWorld world;
    parse(world, "type 'NAMD' { integer zero, one, two; };");

    std::string data("\x00\x02", 2);
    DecodeResult result = decodeResource(
        world.getProgram(), typeDefinition(world, "NAMD"), data);
    BOOST_REQUIRE(result.ok);

    const DataCompound& compound = world.getProgram().data[result.body];
    BOOST_REQUIRE_EQUAL(compound.tokens.size(), 1u);
    const DataItem& item = compound.tokens[0].item;
    BOOST_REQUIRE(item.kind == DataItemKind::Expr);

    const Expr& expr = world.getProgram().exprs[item.expr];
    BOOST_CHECK(expr.kind == ExprKind::Identifier);
    BOOST_CHECK_EQUAL(expr.text, "two");
}

BOOST_AUTO_TEST_CASE(decodeSignExtension)
{
    RezWorld world;
    parse(world, "type 'SIGN' { integer; };");

    std::string data("\xFF\xFF", 2);
    DecodeResult result = decodeResource(
        world.getProgram(), typeDefinition(world, "SIGN"), data);
    BOOST_REQUIRE(result.ok);
    BOOST_CHECK_EQUAL(firstIntValue(world, result), -1);
}

BOOST_AUTO_TEST_CASE(decodeSignedAndUnsignedByte)
{
    RezWorld signedWorld;
    parse(signedWorld, "type 'SBYT' { byte; };");
    std::string data("\xFF", 1);
    DecodeResult signedResult = decodeResource(
        signedWorld.getProgram(), typeDefinition(signedWorld, "SBYT"), data);
    BOOST_REQUIRE(signedResult.ok);
    BOOST_CHECK_EQUAL(firstIntValue(signedWorld, signedResult), -1);

    RezWorld unsignedWorld;
    parse(unsignedWorld, "type 'UBYT' { unsigned byte; };");
    DecodeResult unsignedResult = decodeResource(
        unsignedWorld.getProgram(), typeDefinition(unsignedWorld, "UBYT"), data);
    BOOST_REQUIRE(unsignedResult.ok);
    BOOST_CHECK_EQUAL(firstIntValue(unsignedWorld, unsignedResult), 255);
}

BOOST_AUTO_TEST_CASE(decodeSignedBitString)
{
    RezWorld world;
    parse(world, "type 'BITS' { bitstring[4]; };");

    std::string data("\xA0", 1);
    DecodeResult result = decodeResource(
        world.getProgram(), typeDefinition(world, "BITS"), data);
    BOOST_REQUIRE(result.ok);

    // Bitstrings are signed by default: 1010 in 4 bits is -6.
    BOOST_CHECK_EQUAL(firstIntValue(world, result), -6);
}

BOOST_AUTO_TEST_CASE(decodeUnsignedBitString)
{
    RezWorld world;
    parse(world, "type 'UBIT' { unsigned bitstring[4]; };");

    std::string data("\xA0", 1);
    DecodeResult result = decodeResource(
        world.getProgram(), typeDefinition(world, "UBIT"), data);
    BOOST_REQUIRE(result.ok);
    BOOST_CHECK_EQUAL(firstIntValue(world, result), 10);
}

BOOST_AUTO_TEST_CASE(decodeLengthFieldBeforeVariableString)
{
    RezWorld world;
    parse(world, "type 'LEN ' { integer = End - Start; Start: string; End: };");

    // The leading integer holds the string's length in bits (24 = 3 bytes).
    // Reaching the string's size needs Add/Sub inversion: the stored length
    // gives End, End gives the string's end, and the end gives its size.
    std::string data("\x00\x18" "abc", 5);
    DecodeResult result = decodeResource(
        world.getProgram(), typeDefinition(world, "LEN "), data);
    BOOST_REQUIRE(result.ok);

    const DataCompound& compound = world.getProgram().data[result.body];
    BOOST_REQUIRE_EQUAL(compound.tokens.size(), 1u);
    const Expr& expr =
        world.getProgram().exprs[compound.tokens[0].item.expr];
    BOOST_REQUIRE(expr.kind == ExprKind::StringLit);
    BOOST_CHECK_EQUAL(expr.text, "abc");
}

BOOST_AUTO_TEST_CASE(decodeDividedLengthField)
{
    RezWorld world;
    parse(world,
          "type 'DIV ' { integer = (End - Start) / 8; Start: string; End: };");

    // The leading integer is the string length in bytes (3), so the string is
    // 24 bits. Reaching it needs division inversion for `(End - Start) / 8`.
    std::string data("\x00\x03" "abc", 5);
    DecodeResult result = decodeResource(
        world.getProgram(), typeDefinition(world, "DIV "), data);
    BOOST_REQUIRE(result.ok);

    const DataCompound& compound = world.getProgram().data[result.body];
    BOOST_REQUIRE_EQUAL(compound.tokens.size(), 1u);
    const Expr& expr =
        world.getProgram().exprs[compound.tokens[0].item.expr];
    BOOST_REQUIRE(expr.kind == ExprKind::StringLit);
    BOOST_CHECK_EQUAL(expr.text, "abc");
}

BOOST_AUTO_TEST_CASE(rejectsLengthBeyondTheResourceEnd)
{
    RezWorld world;
    parse(world, "type 'LEN ' { integer = End - Start; Start: string; End: };");

    // The length says 32 bits, but only 24 are available.
    std::string data("\x00\x20" "abc", 5);
    DecodeResult result = decodeResource(
        world.getProgram(), typeDefinition(world, "LEN "), data);
    BOOST_CHECK(!result.ok);
}

BOOST_AUTO_TEST_CASE(decodeCString)
{
    RezWorld world;
    parse(world, "type 'CSTR' { cstring[5]; };");

    // A declared width is the content area; trailing NULs are padding.
    std::string data("abc\0\0", 5);
    const TypeDefinition& type = typeDefinition(world, "CSTR");
    DecodeResult result = decodeResource(world.getProgram(), type, data);
    BOOST_REQUIRE(result.ok);

    Resource resource(ResType("CSTR"), 1, data, "", 0);
    std::string text = formatTypedResource(world.getProgram(), type,
                                           result.body, resource);
    BOOST_CHECK_EQUAL(text, "resource 'CSTR' (1) {\"abc\"};\n");
}

BOOST_AUTO_TEST_CASE(decodeCStringKeepsEmbeddedNul)
{
    RezWorld world;
    parse(world, "type 'CSTR' { cstring[5]; };");

    // Only trailing NULs are padding; an embedded one is content, as in
    // Apple's DeRez (`61 00 62 00 00` renders as "a\0x00b").
    std::string data("a\0b\0\0", 5);
    const TypeDefinition& type = typeDefinition(world, "CSTR");
    DecodeResult result = decodeResource(world.getProgram(), type, data);
    BOOST_REQUIRE(result.ok);

    Resource resource(ResType("CSTR"), 1, data, "", 0);
    std::string text = formatTypedResource(world.getProgram(), type,
                                           result.body, resource);
    BOOST_CHECK_EQUAL(text, "resource 'CSTR' (1) {\"a\\0x00b\"};\n");
}

BOOST_AUTO_TEST_CASE(decodeCStringWithoutRoomForTerminator)
{
    RezWorld world;
    parse(world, "type 'CSTR' { cstring[2]; };");

    // The content fills the declared width exactly, so there is no terminator.
    std::string data("ab", 2);
    const TypeDefinition& type = typeDefinition(world, "CSTR");
    DecodeResult result = decodeResource(world.getProgram(), type, data);
    BOOST_REQUIRE(result.ok);

    Resource resource(ResType("CSTR"), 1, data, "", 0);
    std::string text = formatTypedResource(world.getProgram(), type,
                                           result.body, resource);
    BOOST_CHECK_EQUAL(text, "resource 'CSTR' (1) {\"ab\"};\n");
}

BOOST_AUTO_TEST_CASE(decodeUndeclaredCString)
{
    RezWorld world;
    parse(world, "type 'CSTR' { cstring; };");

    // Without a declared width the field ends after its terminator.
    std::string data("ab\0", 3);
    const TypeDefinition& type = typeDefinition(world, "CSTR");
    DecodeResult result = decodeResource(world.getProgram(), type, data);
    BOOST_REQUIRE(result.ok);

    Resource resource(ResType("CSTR"), 1, data, "", 0);
    std::string text = formatTypedResource(world.getProgram(), type,
                                           result.body, resource);
    BOOST_CHECK_EQUAL(text, "resource 'CSTR' (1) {\"ab\"};\n");
}

BOOST_AUTO_TEST_CASE(rejectsUndeclaredCStringWithoutTerminator)
{
    // Apple falls back to data when a follow-up field rules out treating the
    // last byte as a terminator.
    RezWorld world;
    parse(world, "type 'CSTR' { cstring; integer; };");

    std::string data("abc\x12\x34", 5);
    DecodeResult result = decodeResource(
        world.getProgram(), typeDefinition(world, "CSTR"), data);

    BOOST_CHECK(!result.ok);
    BOOST_CHECK(result.error.find("terminator") != std::string::npos);
}

BOOST_AUTO_TEST_CASE(decodePString)
{
    RezWorld world;
    parse(world, "type 'PST ' { pstring[5]; };");

    // Prefix 3, content padded to the declared five bytes.
    std::string data("\x03" "abc\0\0", 6);
    const TypeDefinition& type = typeDefinition(world, "PST ");
    DecodeResult result = decodeResource(world.getProgram(), type, data);
    BOOST_REQUIRE(result.ok);

    Resource resource(ResType("PST "), 1, data, "", 0);
    std::string text = formatTypedResource(world.getProgram(), type,
                                           result.body, resource);
    BOOST_CHECK_EQUAL(text, "resource 'PST ' (1) {\"abc\"};\n");
}

BOOST_AUTO_TEST_CASE(decodeWString)
{
    RezWorld world;
    parse(world, "type 'WST ' { wstring[5]; };");

    // 16-bit prefix 3, content padded to the declared five bytes.
    std::string data("\x00\x03" "abc\0\0", 7);
    const TypeDefinition& type = typeDefinition(world, "WST ");
    DecodeResult result = decodeResource(world.getProgram(), type, data);
    BOOST_REQUIRE(result.ok);

    Resource resource(ResType("WST "), 1, data, "", 0);
    std::string text = formatTypedResource(world.getProgram(), type,
                                           result.body, resource);
    BOOST_CHECK_EQUAL(text, "resource 'WST ' (1) {\"abc\"};\n");
}

BOOST_AUTO_TEST_CASE(decodeUndeclaredPString)
{
    RezWorld world;
    parse(world, "type 'PST ' { pstring; };");

    // No declared width: the prefix at the field's start gives the size.
    std::string data("\x03" "abc", 4);
    const TypeDefinition& type = typeDefinition(world, "PST ");
    DecodeResult result = decodeResource(world.getProgram(), type, data);
    BOOST_REQUIRE(result.ok);

    Resource resource(ResType("PST "), 1, data, "", 0);
    std::string text = formatTypedResource(world.getProgram(), type,
                                           result.body, resource);
    BOOST_CHECK_EQUAL(text, "resource 'PST ' (1) {\"abc\"};\n");
}

BOOST_AUTO_TEST_CASE(decodeUndeclaredWString)
{
    RezWorld world;
    parse(world, "type 'WST ' { wstring; };");

    // The 16-bit prefix gives the size of the undeclared field.
    std::string data("\x00\x03" "abc", 5);
    const TypeDefinition& type = typeDefinition(world, "WST ");
    DecodeResult result = decodeResource(world.getProgram(), type, data);
    BOOST_REQUIRE(result.ok);

    Resource resource(ResType("WST "), 1, data, "", 0);
    std::string text = formatTypedResource(world.getProgram(), type,
                                           result.body, resource);
    BOOST_CHECK_EQUAL(text, "resource 'WST ' (1) {\"abc\"};\n");
}

BOOST_AUTO_TEST_CASE(trailingPlainStringNeedsByteAlignedEnd)
{
    RezWorld world;
    parse(world, "type 'TAIL' { integer; string; };");

    // The trailing string has no size of its own. By default its end would
    // come from reversing the implicit align, which is not invertible, so the
    // resource falls back to data.
    std::string data("\x00\x03" "abc", 5);
    DecodeResult strict = decodeResource(
        world.getProgram(), typeDefinition(world, "TAIL"), data);
    BOOST_CHECK(!strict.ok);

    // Taking the fields to end at the resource end settles the string.
    DecodeResult relaxed = decodeResource(
        world.getProgram(), typeDefinition(world, "TAIL"), data, true);
    BOOST_REQUIRE(relaxed.ok);

    const DataCompound& compound = world.getProgram().data[relaxed.body];
    BOOST_REQUIRE_EQUAL(compound.tokens.size(), 2u);
    const Expr& expr =
        world.getProgram().exprs[compound.tokens[1].item.expr];
    BOOST_REQUIRE(expr.kind == ExprKind::StringLit);
    BOOST_CHECK_EQUAL(expr.text, "abc");
}

BOOST_AUTO_TEST_CASE(byteAlignedEndRejectsUnclaimedBytes)
{
    RezWorld world;
    parse(world, "type 'ONLY' { integer; };");

    // The integer is 16 bits, so the fields cannot fill a 5-byte resource.
    std::string data("\x00\x03" "abc", 5);
    DecodeResult result = decodeResource(
        world.getProgram(), typeDefinition(world, "ONLY"), data, true);
    BOOST_CHECK(!result.ok);
}

BOOST_AUTO_TEST_CASE(byteAlignedEndRejectsTrailingPadding)
{
    RezWorld world;
    parse(world, "type 'NIB ' { bitstring[4]; };");

    // The implicit align covers the rest of the byte; without it the 4-bit
    // field cannot reach the resource end.
    std::string data("\xA0", 1);
    DecodeResult strict = decodeResource(
        world.getProgram(), typeDefinition(world, "NIB "), data);
    BOOST_CHECK(strict.ok);

    DecodeResult forced = decodeResource(
        world.getProgram(), typeDefinition(world, "NIB "), data, true);
    BOOST_CHECK(!forced.ok);
}

BOOST_AUTO_TEST_CASE(roundTripMismatchIsReported)
{
    RezWorld world;
    parse(world, "type 'PSX ' { pstring[3]; };");

    // The prefix says five bytes, but the declared width leaves room for
    // three. The decoder trusts the width, so recompiling writes prefix three
    // and the oracle rejects the result.
    std::string data("\x05" "abc", 4);
    const TypeDefinition& type = typeDefinition(world, "PSX ");
    DecodeResult result = decodeResource(world.getProgram(), type, data);

    BOOST_REQUIRE(!result.ok);
    BOOST_CHECK(result.body.valid());
    BOOST_REQUIRE(result.mismatch);
    BOOST_CHECK_EQUAL(result.mismatch->offset, 0u);
    BOOST_CHECK_EQUAL(result.mismatch->bit, 5u);
    BOOST_CHECK_EQUAL(result.mismatch->actualSize, 4u);
    BOOST_CHECK_EQUAL(result.mismatch->expectedSize, 4u);
    BOOST_CHECK_EQUAL(result.mismatch->actual, data);
    BOOST_CHECK_EQUAL(result.mismatch->expected, std::string("\x03" "abc", 4));

    Resource resource(ResType("PSX "), 1, data, "", 0);
    std::string comments = formatDecodeComments(world.getProgram(), type,
                                                resource, result);
    BOOST_CHECK_EQUAL(
        comments,
        "// DeRez: round-trip verification failed; using data\n"
        "// decoded resource:\n"
        "// resource 'PSX ' (1) {\"abc\"};\n"
        "// round-trip mismatch at byte 0, bit 5 (bit 0 is the most significant)\n"
        "//   input:      4 bytes: 05 61 62 63\n"
        "//   recompiled: 4 bytes: 03 61 62 63\n");
}

BOOST_AUTO_TEST_CASE(decodeCommentsWithoutDecodedBody)
{
    RezWorld world;
    parse(world, "type 'TAIL' { integer; string; };");

    // The trailing string has no size of its own, so no body is built at all.
    std::string data("\x00\x03" "abc", 5);
    const TypeDefinition& type = typeDefinition(world, "TAIL");
    DecodeResult result = decodeResource(world.getProgram(), type, data);

    BOOST_REQUIRE(!result.ok);
    BOOST_CHECK(!result.body.valid());
    BOOST_CHECK(!result.mismatch);
    BOOST_CHECK(formatLocation(result.location).empty());

    Resource resource(ResType("TAIL"), 6, data, "", 0);
    std::string comments = formatDecodeComments(world.getProgram(), type,
                                                resource, result);
    BOOST_CHECK_EQUAL(
        comments,
        "// DeRez: no interpretation of the resource was found; using data\n");
}

BOOST_AUTO_TEST_CASE(successfulDecodeHasNoComments)
{
    RezWorld world;
    parse(world, "type 'OK  ' { integer; };");

    std::string data("\x12\x34", 2);
    const TypeDefinition& type = typeDefinition(world, "OK  ");
    DecodeResult result = decodeResource(world.getProgram(), type, data);
    BOOST_REQUIRE(result.ok);

    Resource resource(ResType("OK  "), 1, data, "", 0);
    BOOST_CHECK_EQUAL(
        formatDecodeComments(world.getProgram(), type, resource, result), "");
}

BOOST_AUTO_TEST_CASE(typedResourceOutput)
{
    RezWorld world;
    parse(world, "type 'TYP ' { integer zero, one; hex byte flags; };");

    std::string data("\x00\x01\xAB", 3);
    const TypeDefinition& type = typeDefinition(world, "TYP ");
    DecodeResult result = decodeResource(world.getProgram(), type, data);
    BOOST_REQUIRE(result.ok);

    Resource resource(ResType("TYP "), 1, data, "", 0);
    std::string text = formatTypedResource(world.getProgram(), type,
                                           result.body, resource);
    BOOST_CHECK_EQUAL(text, "resource 'TYP ' (1) {one, $AB};\n");
}

BOOST_AUTO_TEST_CASE(typedStringOutput)
{
    RezWorld world;
    parse(world, "type 'STR ' { string[3]; };");

    std::string data("abc", 3);
    const TypeDefinition& type = typeDefinition(world, "STR ");
    DecodeResult result = decodeResource(world.getProgram(), type, data);
    BOOST_REQUIRE(result.ok);

    Resource resource(ResType("STR "), 1, data, "", 0);
    std::string text = formatTypedResource(world.getProgram(), type,
                                           result.body, resource);
    BOOST_CHECK_EQUAL(text, "resource 'STR ' (1) {\"abc\"};\n");
}

BOOST_AUTO_TEST_CASE(typedHexStringOutput)
{
    RezWorld world;
    parse(world, "type 'HSTR' { hex string[4]; };");

    std::string data("\x00\x11\x22\x33", 4);
    const TypeDefinition& type = typeDefinition(world, "HSTR");
    DecodeResult result = decodeResource(world.getProgram(), type, data);
    BOOST_REQUIRE(result.ok);

    Resource resource(ResType("HSTR"), 1, data, "", 0);
    std::string text = formatTypedResource(world.getProgram(), type,
                                           result.body, resource);
    BOOST_CHECK_EQUAL(text, "resource 'HSTR' (1) {$\"0011 2233\"};\n");
}

// A long string is written as adjacent literals, which Rez concatenates.
BOOST_AUTO_TEST_CASE(typedLongStringOutputWraps)
{
    RezWorld world;
    parse(world, "type 'STR ' { pstring; };");

    std::string data;
    data.push_back(static_cast<char>(200));
    data.append(200, 'a');

    const TypeDefinition& type = typeDefinition(world, "STR ");
    DecodeResult result = decodeResource(world.getProgram(), type, data);
    BOOST_REQUIRE(result.ok);

    Resource resource(ResType("STR "), 1, data, "", 0);
    std::string text = formatTypedResource(world.getProgram(), type,
                                           result.body, resource);

    const std::string chunk(60, 'a');
    const std::string tail(20, 'a');
    BOOST_CHECK_EQUAL(text, std::string("resource 'STR ' (1) {\n")
                            + "    \"" + chunk + "\"\n"
                            + "    \"" + chunk + "\"\n"
                            + "    \"" + chunk + "\"\n"
                            + "    \"" + tail + "\"\n"
                            + "};\n");
}

// Hex strings wrap at the same 16-byte window as a data statement's hex dump.
BOOST_AUTO_TEST_CASE(typedLongHexStringOutputWraps)
{
    RezWorld world;
    parse(world, "type 'HXS2' { hex string[40]; };");

    std::string data;
    for(int i = 0; i < 40; ++i)
        data.push_back(static_cast<char>(i));

    const TypeDefinition& type = typeDefinition(world, "HXS2");
    DecodeResult result = decodeResource(world.getProgram(), type, data);
    BOOST_REQUIRE(result.ok);

    Resource resource(ResType("HXS2"), 1, data, "", 0);
    std::string text = formatTypedResource(world.getProgram(), type,
                                           result.body, resource);
    BOOST_CHECK_EQUAL(text, "resource 'HXS2' (1) {\n"
                            "    $\"0001 0203 0405 0607 0809 0A0B 0C0D 0E0F\"\n"
                            "    $\"1011 1213 1415 1617 1819 1A1B 1C1D 1E1F\"\n"
                            "    $\"2021 2223 2425 2627\"\n"
                            "};\n");
}

BOOST_AUTO_TEST_CASE(decodesATrailingArray)
{
    RezWorld world;
    // The array ends at the resource end, so the tail decision has to grow until
    // the tail is empty.
    parse(world, "type 'ARR ' { array { integer; }; };");

    std::string data("\x00\x0A\x00\x14\x00\x1E", 6);
    const TypeDefinition& type = typeDefinition(world, "ARR ");
    DecodeResult result = decodeResource(world.getProgram(), type, data);
    BOOST_REQUIRE(result.ok);

    Resource resource(ResType("ARR "), 1, data, "", 0);
    std::string text = formatTypedResource(world.getProgram(), type,
                                           result.body, resource);
    BOOST_CHECK_EQUAL(text, "resource 'ARR ' (1) {{10, 20, 30}};\n");
}

BOOST_AUTO_TEST_CASE(decodesAnArrayBeforeAFixedSizeField)
{
    RezWorld world;
    // The following field pins the array's end, so exactly three elements fit.
    parse(world, "type 'MIDA' { array { integer; }; integer last; };");

    std::string data("\x00\x01\x00\x02\x00\x03\x00\x04", 8);
    const TypeDefinition& type = typeDefinition(world, "MIDA");
    DecodeResult result = decodeResource(world.getProgram(), type, data);
    BOOST_REQUIRE(result.ok);

    Resource resource(ResType("MIDA"), 1, data, "", 0);
    std::string text = formatTypedResource(world.getProgram(), type,
                                           result.body, resource);
    BOOST_CHECK_EQUAL(text, "resource 'MIDA' (1) {{1, 2, 3}, 4};\n");
}

BOOST_AUTO_TEST_CASE(aDeclaredCountClosesTheArray)
{
    RezWorld world;
    // The declared count is a fact before any move, so the array closes in the
    // safe batch.
    parse(world, "type 'DCNT' { array items [2] { integer; }; };");

    std::string data("\x00\x0A\x00\x14", 4);
    const TypeDefinition& type = typeDefinition(world, "DCNT");
    DecodeResult result = decodeResource(world.getProgram(), type, data);
    BOOST_REQUIRE(result.ok);

    Resource resource(ResType("DCNT"), 1, data, "", 0);
    std::string text = formatTypedResource(world.getProgram(), type,
                                           result.body, resource);
    BOOST_CHECK_EQUAL(text, "resource 'DCNT' (1) {{10, 20}};\n");
}

BOOST_AUTO_TEST_CASE(decodesAnEmptyArray)
{
    RezWorld world;
    parse(world, "type 'EMPT' { array { integer; }; };");

    std::string data;
    const TypeDefinition& type = typeDefinition(world, "EMPT");
    DecodeResult result = decodeResource(world.getProgram(), type, data);
    BOOST_REQUIRE(result.ok);

    Resource resource(ResType("EMPT"), 1, data, "", 0);
    std::string text = formatTypedResource(world.getProgram(), type,
                                           result.body, resource);
    BOOST_CHECK_EQUAL(text, "resource 'EMPT' (1) {{}};\n");
}

BOOST_AUTO_TEST_CASE(decodesAnArrayOfMultiFieldElements)
{
    RezWorld world;
    // Element values are flat: two elements of two fields read back in order.
    parse(world, "type 'PAIR' { array { integer a; integer b; }; };");

    std::string data("\x00\x01\x00\x02\x00\x03\x00\x04", 8);
    const TypeDefinition& type = typeDefinition(world, "PAIR");
    DecodeResult result = decodeResource(world.getProgram(), type, data);
    BOOST_REQUIRE(result.ok);

    Resource resource(ResType("PAIR"), 1, data, "", 0);
    std::string text = formatTypedResource(world.getProgram(), type,
                                           result.body, resource);
    BOOST_CHECK_EQUAL(text, "resource 'PAIR' (1) {{1, 2, 3, 4}};\n");
}

BOOST_AUTO_TEST_CASE(decodesAnArrayIndexedByItsSubscript)
{
    RezWorld world;
    // The manual's xyzy idiom: each element's value is its own one-based index.
    // The stored bits check the subscripts the cons moves assigned, and the
    // field is schema-valued, so the elements carry no values in the output.
    parse(world,
          "type 'IDX ' { array items { integer = $$ArrayIndex(items); }; };");

    std::string data("\x00\x01\x00\x02", 4);
    const TypeDefinition& type = typeDefinition(world, "IDX ");
    DecodeResult result = decodeResource(world.getProgram(), type, data);
    BOOST_REQUIRE(result.ok);

    Resource resource(ResType("IDX "), 1, data, "", 0);
    std::string text = formatTypedResource(world.getProgram(), type,
                                           result.body, resource);
    BOOST_CHECK_EQUAL(text, "resource 'IDX ' (1) {{, }};\n");
}

BOOST_AUTO_TEST_CASE(decodesAnArrayOfConstantElements)
{
    RezWorld world;
    // Elements with no values are counted by their separators; DeRez writes
    // commas between them, so two elements read back as two.
    parse(world, "type 'CONS' { array { integer = 7; }; };");

    std::string data("\x00\x07\x00\x07", 4);
    const TypeDefinition& type = typeDefinition(world, "CONS");
    DecodeResult result = decodeResource(world.getProgram(), type, data);
    BOOST_REQUIRE(result.ok);

    Resource resource(ResType("CONS"), 1, data, "", 0);
    std::string text = formatTypedResource(world.getProgram(), type,
                                           result.body, resource);
    BOOST_CHECK_EQUAL(text, "resource 'CONS' (1) {{, }};\n");
}

BOOST_AUTO_TEST_CASE(wideArraysPrintOnOneLine)
{
    RezWorld normalWorld;
    parse(normalWorld, "type 'NARR' { array { integer; }; };");
    RezWorld wideWorld;
    parse(wideWorld, "type 'WIDE' { wide array { integer; }; };");

    std::string data("\x27\x10\x4E\x20\x75\x30", 6);   // 10000, 20000, 30000

    // The width forces a normal array to break between its elements, while a
    // wide array uses DeRez's wide display format and stays on one line.
    RenderOptions options;
    options.maxWidth = 20;

    const TypeDefinition& normal = typeDefinition(normalWorld, "NARR");
    DecodeResult normalResult =
        decodeResource(normalWorld.getProgram(), normal, data);
    BOOST_REQUIRE(normalResult.ok);

    Resource normalResource(ResType("NARR"), 1, data, "", 0);
    BOOST_CHECK_EQUAL(
        formatTypedResource(normalWorld.getProgram(), normal,
                            normalResult.body, normalResource, options),
        "resource 'NARR' (1) {\n"
        "    {\n"
        "        10000,\n"
        "        20000,\n"
        "        30000\n"
        "    }\n"
        "};\n");

    const TypeDefinition& wide = typeDefinition(wideWorld, "WIDE");
    DecodeResult wideResult = decodeResource(wideWorld.getProgram(), wide, data);
    BOOST_REQUIRE(wideResult.ok);

    Resource wideResource(ResType("WIDE"), 1, data, "", 0);
    BOOST_CHECK_EQUAL(
        formatTypedResource(wideWorld.getProgram(), wide, wideResult.body,
                            wideResource, options),
        "resource 'WIDE' (1) {\n"
        "    {10000, 20000, 30000}\n"
        "};\n");
}

BOOST_AUTO_TEST_CASE(rejectsNonZeroPadding)
{
    RezWorld world;
    parse(world, "type 'BITS' { bitstring[4]; };");

    // The low nibble is final-byte padding and must be zero.
    std::string data("\xAF", 1);
    DecodeResult result = decodeResource(
        world.getProgram(), typeDefinition(world, "BITS"), data);

    BOOST_CHECK(!result.ok);
    BOOST_CHECK(result.error.find("non-zero padding") != std::string::npos);
}

BOOST_AUTO_TEST_CASE(rejectsSchemaValueMismatch)
{
    RezWorld world;
    parse(world, "type 'CNST' { integer = 5; };");

    std::string data("\x00\x06", 2);
    const TypeDefinition& type = typeDefinition(world, "CNST");
    DecodeResult result = decodeResource(world.getProgram(), type, data);

    // The field's schema value is checked against its bits during propagation,
    // so the mismatch is reported before the round-trip gate.
    BOOST_CHECK(!result.ok);
    BOOST_CHECK(result.error.find("contradiction") != std::string::npos);
    BOOST_CHECK(!result.body.valid());

    // The failure is attributed to the equation's source location.
    BOOST_CHECK_EQUAL(result.location.begin.line, 1u);
    BOOST_CHECK(!formatLocation(result.location).empty());

    Resource resource(ResType("CNST"), 1, data, "", 0);
    std::string comments =
        formatDecodeComments(world.getProgram(), type, resource, result);
    BOOST_CHECK_EQUAL(comments, "// DeRez: " + formatLocation(result.location)
                                    + ": " + result.error
                                    + "; using data\n");
}

BOOST_AUTO_TEST_CASE(byteFieldAcceptsBothSpellingsOfAPattern)
{
    std::string data("\xFF", 1);

    RezWorld positive;
    parse(positive, "type 'BITS' { byte = 0xFF; };");
    BOOST_CHECK(decodeResource(positive.getProgram(),
                               typeDefinition(positive, "BITS"), data)
                    .ok);

    RezWorld negative;
    parse(negative, "type 'BITS' { byte = -1; };");
    BOOST_CHECK(decodeResource(negative.getProgram(),
                               typeDefinition(negative, "BITS"), data)
                    .ok);
}

BOOST_AUTO_TEST_CASE(rejectsSchemaValueOutsideTheFieldWidth)
{
    RezWorld world;
    parse(world, "type 'BITS' { byte = 256; };");

    std::string data("\x00", 1);
    DecodeResult result = decodeResource(
        world.getProgram(), typeDefinition(world, "BITS"), data);

    BOOST_CHECK(!result.ok);
    BOOST_CHECK(result.error.find("too big to fit") != std::string::npos);
}

BOOST_AUTO_TEST_CASE(decodeSwitchPicksTheBranchWhoseKeyMatches)
{
    RezWorld world;
    // Both cases are four bytes, so only the key constant can select one.
    // `low` is tried first and must be rolled back.
    parse(world,
          "type 'SWT1' { switch { case low: integer = 1; integer;"
          " case high: integer = 2; integer; }; };");

    std::string data("\x00\x02\x00\x2A", 4);   // key 2, value 42
    const TypeDefinition& type = typeDefinition(world, "SWT1");
    DecodeResult result = decodeResource(world.getProgram(), type, data);
    BOOST_REQUIRE(result.ok);

    Resource resource(ResType("SWT1"), 1, data, "", 0);
    std::string text = formatTypedResource(world.getProgram(), type,
                                           result.body, resource);
    BOOST_CHECK_EQUAL(text, "resource 'SWT1' (1) {high {42}};\n");
}

BOOST_AUTO_TEST_CASE(decodeSwitchUsesTheBranchThatFits)
{
    RezWorld world;
    // `small` is only four bytes, so the six-byte resource rules it out on
    // size alone.
    parse(world,
          "type 'SWT2' { switch { case small: integer = 1; integer;"
          " case big: integer = 2; longint; }; };");

    std::string data("\x00\x02\x00\x00\x00\x2A", 6);   // key 2, value 42
    const TypeDefinition& type = typeDefinition(world, "SWT2");
    DecodeResult result = decodeResource(world.getProgram(), type, data);
    BOOST_REQUIRE(result.ok);

    Resource resource(ResType("SWT2"), 1, data, "", 0);
    std::string text = formatTypedResource(world.getProgram(), type,
                                           result.body, resource);
    BOOST_CHECK_EQUAL(text, "resource 'SWT2' (1) {big {42}};\n");
}

BOOST_AUTO_TEST_CASE(decodeNestedSwitch)
{
    RezWorld world;
    parse(world,
          "type 'SWT3' { switch { case outer: integer = 1;"
          " switch { case inner: integer = 2; byte; }; }; };");

    std::string data("\x00\x01\x00\x02\x05", 5);
    const TypeDefinition& type = typeDefinition(world, "SWT3");
    DecodeResult result = decodeResource(world.getProgram(), type, data);
    BOOST_REQUIRE(result.ok);

    Resource resource(ResType("SWT3"), 1, data, "", 0);
    std::string text = formatTypedResource(world.getProgram(), type,
                                           result.body, resource);
    BOOST_CHECK_EQUAL(text, "resource 'SWT3' (1) {outer {inner {5}}};\n");
}

BOOST_AUTO_TEST_CASE(decodeEmptySwitchCase)
{
    RezWorld world;
    parse(world, "type 'SWT4' { integer; switch { case none: ; }; };");

    std::string data("\x00\x04", 2);
    const TypeDefinition& type = typeDefinition(world, "SWT4");
    DecodeResult result = decodeResource(world.getProgram(), type, data);
    BOOST_REQUIRE(result.ok);

    Resource resource(ResType("SWT4"), 1, data, "", 0);
    std::string text = formatTypedResource(world.getProgram(), type,
                                           result.body, resource);
    BOOST_CHECK_EQUAL(text, "resource 'SWT4' (1) {4, none {\n    }};\n");
}

BOOST_AUTO_TEST_CASE(rejectsSwitchWithoutAFittingBranch)
{
    RezWorld world;
    parse(world, "type 'SWT5' { switch { case only: integer = 9; }; };");

    // The stored key is 1, but the only case declares 9.
    std::string data("\x00\x01", 2);
    DecodeResult result = decodeResource(
        world.getProgram(), typeDefinition(world, "SWT5"), data);
    BOOST_CHECK(!result.ok);
}

BOOST_AUTO_TEST_CASE(decodeSwitchBacktracksOutOfAnIncompleteBranch)
{
    RezWorld world;
    // Both branches match the key. The first ends in a string whose size only
    // the (non-invertible) implicit align could give, so the reconstruction
    // fails and the search has to try the second branch.
    parse(world,
          "type 'MIX2' { switch {"
          " case bad: integer = 1; point; string;"
          " case good: integer = 1; integer; integer; }; };");

    std::string data("\x00\x01\x00\x05\x00\x06", 6);
    const TypeDefinition& type = typeDefinition(world, "MIX2");
    DecodeResult result = decodeResource(world.getProgram(), type, data);
    BOOST_REQUIRE(result.ok);

    Resource resource(ResType("MIX2"), 1, data, "", 0);
    std::string text = formatTypedResource(world.getProgram(), type,
                                           result.body, resource);
    BOOST_CHECK_EQUAL(text, "resource 'MIX2' (1) {good {5, 6}};\n");

    // The successful attempt adds the case body and the result. The point the
    // failed attempt decoded must be gone; without the watermark it would
    // still be here and the result would sit at index 2.
    BOOST_CHECK_EQUAL(world.getProgram().data.size(), 2u);
    BOOST_CHECK_EQUAL(result.body.value, 1u);
}

BOOST_AUTO_TEST_CASE(failedDecodeLeavesTheDataPoolUntouched)
{
    RezWorld world;
    parse(world, "type 'FULL' { point; string; };");

    // The point decodes before the trailing string stops the reconstruction,
    // because the string's size needs a back anchor that the implicit align
    // cannot provide.
    std::string data("\x00\x01\x00\x02\x00\x03", 6);
    DecodeResult result = decodeResource(
        world.getProgram(), typeDefinition(world, "FULL"), data);

    BOOST_CHECK(!result.ok);
    BOOST_CHECK_EQUAL(world.getProgram().data.size(), 0u);
}

BOOST_AUTO_TEST_CASE(decodeSafeChoicesBeforeBranching)
{
    RezWorld world;
    // Two single-case switches are safe and are applied in one batch; the third
    // is the only choice that is actually branched on.
    parse(world,
          "type 'MANY' {"
          " switch { case one: integer = 1; integer; };"
          " switch { case two: integer = 2; integer; };"
          " switch { case a: integer = 3; integer;"
          "          case b: integer = 4; integer; }; };");

    std::string data("\x00\x01\x00\x0A\x00\x02\x00\x0B\x00\x03\x00\x0C", 12);
    const TypeDefinition& type = typeDefinition(world, "MANY");
    DecodeResult result = decodeResource(world.getProgram(), type, data);
    BOOST_REQUIRE(result.ok);

    Resource resource(ResType("MANY"), 1, data, "", 0);
    std::string text = formatTypedResource(world.getProgram(), type,
                                           result.body, resource);
    BOOST_CHECK_EQUAL(text,
                      "resource 'MANY' (1) {one {10}, two {11}, a {12}};\n");
}

BOOST_AUTO_TEST_CASE(aCountReferenceDecidesTheArray)
{
    RezWorld world;
    // The stored $$CountOf value pins the count: the array can only end where the
    // following integer reads back the number of elements. The field itself is
    // schema-valued, so it occupies bits but emits nothing.
    parse(world,
          "type 'CNTS' { array A { integer; }; integer = $$CountOf(A); };");

    std::string data("\x00\x01\x00\x02\x00\x02", 6);
    const TypeDefinition& type = typeDefinition(world, "CNTS");
    DecodeResult result = decodeResource(world.getProgram(), type, data);
    BOOST_REQUIRE(result.ok);

    Resource resource(ResType("CNTS"), 1, data, "", 0);
    std::string text = formatTypedResource(world.getProgram(), type,
                                           result.body, resource);
    BOOST_CHECK_EQUAL(text, "resource 'CNTS' (1) {{1, 2}};\n");
}

BOOST_AUTO_TEST_CASE(preservesIdentifierSpellingInOutput)
{
    RezWorld world;
    // Named values and case tags are printed as they are spelt in the type
    // definition, not in the lower case the compiler matches them under.
    parse(world,
          "type 'CASE' {"
          " integer MyOn = 1, MyOff = 0;"
          " switch {"
          "  case FirstCase: integer = 1; integer Value;"
          "  case SecondCase: integer = 2; integer Value;"
          " };"
          "};");

    std::string data("\x00\x01\x00\x01\x00\x2A", 6);   // MyOn, key 1, value 42
    const TypeDefinition& type = typeDefinition(world, "CASE");
    DecodeResult result = decodeResource(world.getProgram(), type, data);
    BOOST_REQUIRE(result.ok);

    Resource resource(ResType("CASE"), 1, data, "", 0);
    std::string text = formatTypedResource(world.getProgram(), type,
                                           result.body, resource);
    BOOST_CHECK_EQUAL(text, "resource 'CASE' (1) {MyOn, FirstCase {42}};\n");
}

BOOST_AUTO_TEST_CASE(rejectsWhenEveryAlternativeFails)
{
    RezWorld world;
    // A complete set whose alternatives all contradict the key: exhausting it
    // fails the branch, and the driver can only report that nothing was found.
    parse(world,
          "type 'FAIL' { switch {"
          " case a: integer = 8; integer;"
          " case b: integer = 9; integer; }; };");

    std::string data("\x00\x01\x00\x00", 4);
    DecodeResult result = decodeResource(
        world.getProgram(), typeDefinition(world, "FAIL"), data);

    BOOST_CHECK(!result.ok);
    BOOST_CHECK_EQUAL(result.error,
                      "no interpretation of the resource was found");
}

BOOST_AUTO_TEST_SUITE_END()
