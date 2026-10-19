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
    rez::DocArena arena;
    rez::DocId doc = rez::concat(arena, {
        rez::text(arena, "a"),
        rez::indent(arena, rez::concat(arena, {
            rez::hardline(arena),
            rez::text(arena, "b")
        }))
    });

    BOOST_CHECK_EQUAL(rez::render(arena, doc), "a\n    b\n");
}

BOOST_AUTO_TEST_CASE(tabIndentation)
{
    rez::DocArena arena;
    rez::DocId doc = rez::concat(arena, {
        rez::text(arena, "a"),
        rez::indent(arena, rez::concat(arena, {
            rez::hardline(arena),
            rez::text(arena, "b")
        }))
    });

    rez::RenderOptions options;
    options.indentStyle = rez::IndentStyle::Tabs;
    BOOST_CHECK_EQUAL(rez::render(arena, doc, options), "a\n\tb\n");
}

BOOST_AUTO_TEST_CASE(spaceAlignment)
{
    rez::DocArena arena;
    rez::DocId doc = rez::concat(arena, {
        rez::text(arena, "abcde"),
        rez::align(arena, rez::concat(arena, {
            rez::hardline(arena),
            rez::text(arena, "x")
        }))
    });

    BOOST_CHECK_EQUAL(rez::render(arena, doc), "abcde\n     x\n");
}

BOOST_AUTO_TEST_CASE(tabAlignment)
{
    rez::DocArena arena;
    rez::DocId doc = rez::concat(arena, {
        rez::text(arena, "abcde"),
        rez::align(arena, rez::concat(arena, {
            rez::hardline(arena),
            rez::text(arena, "x")
        }))
    });

    rez::RenderOptions options;
    options.indentStyle = rez::IndentStyle::Tabs;
    BOOST_CHECK_EQUAL(rez::render(arena, doc, options), "abcde\n\t x\n");
}

BOOST_AUTO_TEST_CASE(groupFits)
{
    rez::DocArena arena;
    rez::DocId body = rez::concat(arena, {
        rez::text(arena, "{"),
        rez::indent(arena, rez::concat(arena, {
            rez::softline(arena),
            rez::text(arena, "a"),
            rez::text(arena, ","),
            rez::line(arena),
            rez::text(arena, "b")
        })),
        rez::softline(arena),
        rez::text(arena, "}")
    });

    BOOST_CHECK_EQUAL(rez::render(arena, rez::group(arena, body)), "{a, b}\n");
}

BOOST_AUTO_TEST_CASE(groupBreaks)
{
    rez::DocArena arena;
    rez::DocId body = rez::concat(arena, {
        rez::text(arena, "{"),
        rez::indent(arena, rez::concat(arena, {
            rez::softline(arena),
            rez::text(arena, "a"),
            rez::text(arena, ","),
            rez::line(arena),
            rez::text(arena, "b")
        })),
        rez::softline(arena),
        rez::text(arena, "}")
    });

    rez::RenderOptions options;
    options.maxWidth = 5;
    BOOST_CHECK_EQUAL(rez::render(arena, rez::group(arena, body), options),
                      "{\n    a,\n    b\n}\n");
}

BOOST_AUTO_TEST_CASE(dataResourceWithNameAndAttributes)
{
    Resource resource(ResType("TEST"), 1, std::string("\x01\x02\x03", 3),
                      "name", 0x20);

    BOOST_CHECK_EQUAL(rez::formatDataResource(resource),
                      "data 'TEST' (1, \"name\", purgeable) {\n"
                      "    $\"0102 03\"\n"
                      "};\n");
}

BOOST_AUTO_TEST_CASE(emptyDataResource)
{
    Resource resource(ResType("ATTR"), -1, "", "", 0x81);

    BOOST_CHECK_EQUAL(rez::formatDataResource(resource),
                      "data 'ATTR' (-1, 0x81) {\n"
                      "};\n");
}

BOOST_AUTO_TEST_SUITE_END()
