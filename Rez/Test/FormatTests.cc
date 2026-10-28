#define BOOST_TEST_MODULE FormatTests
#define BOOST_TEST_DYN_LINK
#define BOOST_TEST_MAIN
#include <boost/test/unit_test.hpp>

#include <string>

#include "Format.h"
#include "ResourceFork.h"

BOOST_AUTO_TEST_SUITE(FormatSuite)

BOOST_AUTO_TEST_CASE(spaceIndentation)
{
    DocArena arena;
    DocId doc = concat(arena, {
        text(arena, "a"),
        indent(arena, concat(arena, {
            hardline(arena),
            text(arena, "b")
        }))
    });

    BOOST_CHECK_EQUAL(render(arena, doc), "a\n    b\n");
}

BOOST_AUTO_TEST_CASE(tabIndentation)
{
    DocArena arena;
    DocId doc = concat(arena, {
        text(arena, "a"),
        indent(arena, concat(arena, {
            hardline(arena),
            text(arena, "b")
        }))
    });

    RenderOptions options;
    options.indentStyle = IndentStyle::Tabs;
    BOOST_CHECK_EQUAL(render(arena, doc, options), "a\n\tb\n");
}

BOOST_AUTO_TEST_CASE(spaceAlignment)
{
    DocArena arena;
    DocId doc = concat(arena, {
        text(arena, "abcde"),
        align(arena, concat(arena, {
            hardline(arena),
            text(arena, "x")
        }))
    });

    BOOST_CHECK_EQUAL(render(arena, doc), "abcde\n     x\n");
}

BOOST_AUTO_TEST_CASE(tabAlignment)
{
    DocArena arena;
    DocId doc = concat(arena, {
        text(arena, "abcde"),
        align(arena, concat(arena, {
            hardline(arena),
            text(arena, "x")
        }))
    });

    RenderOptions options;
    options.indentStyle = IndentStyle::Tabs;
    BOOST_CHECK_EQUAL(render(arena, doc, options), "abcde\n\t x\n");
}

BOOST_AUTO_TEST_CASE(groupFits)
{
    DocArena arena;
    DocId body = concat(arena, {
        text(arena, "{"),
        indent(arena, concat(arena, {
            softline(arena),
            text(arena, "a"),
            text(arena, ","),
            line(arena),
            text(arena, "b")
        })),
        softline(arena),
        text(arena, "}")
    });

    BOOST_CHECK_EQUAL(render(arena, group(arena, body)), "{a, b}\n");
}

BOOST_AUTO_TEST_CASE(groupBreaks)
{
    DocArena arena;
    DocId body = concat(arena, {
        text(arena, "{"),
        indent(arena, concat(arena, {
            softline(arena),
            text(arena, "a"),
            text(arena, ","),
            line(arena),
            text(arena, "b")
        })),
        softline(arena),
        text(arena, "}")
    });

    RenderOptions options;
    options.maxWidth = 5;
    BOOST_CHECK_EQUAL(render(arena, group(arena, body), options),
                      "{\n    a,\n    b\n}\n");
}

BOOST_AUTO_TEST_CASE(dataResourceWithNameAndAttributes)
{
    Resource resource(ResType("TEST"), 1, std::string("\x01\x02\x03", 3),
                      "name", 0x20);

    BOOST_CHECK_EQUAL(formatDataResource(resource),
                      "data 'TEST' (1, \"name\", purgeable) {\n"
                      "    $\"0102 03\"\n"
                      "};\n");
}

BOOST_AUTO_TEST_CASE(longResourceNameWraps)
{
    const std::string name(100, 'n');
    Resource resource(ResType("TEST"), 1, std::string("\x01", 1), name, 0x81);

    const std::string chunk(60, 'n');
    const std::string tail(40, 'n');
    BOOST_CHECK_EQUAL(formatDataResource(resource),
                      std::string("data 'TEST' (1,\n")
                          + "    \"" + chunk + "\"\n"
                          + "    \"" + tail + "\", 0x81) {\n"
                          + "    $\"01\"\n"
                          + "};\n");
}

BOOST_AUTO_TEST_CASE(emptyDataResource)
{
    Resource resource(ResType("ATTR"), -1, "", "", 0x81);

    BOOST_CHECK_EQUAL(formatDataResource(resource),
                      "data 'ATTR' (-1, 0x81) {\n"
                      "};\n");
}

BOOST_AUTO_TEST_CASE(commentBlock)
{
    BOOST_CHECK_EQUAL(formatCommentBlock(""), "");
    BOOST_CHECK_EQUAL(formatCommentBlock("one"), "// one\n");
    BOOST_CHECK_EQUAL(formatCommentBlock("one\ntwo\n"), "// one\n// two\n");
    BOOST_CHECK_EQUAL(formatCommentBlock("one\n\ntwo"),
                      "// one\n//\n// two\n");
}

BOOST_AUTO_TEST_SUITE_END()
