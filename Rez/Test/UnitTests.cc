#define BOOST_TEST_MODULE UnitTests
#define BOOST_TEST_DYN_LINK
#define BOOST_TEST_MAIN
#include <boost/test/unit_test.hpp>

#include "RezLexer.h"
#include "RezParser.generated.hh"
#include "RezWorld.h"
#include "Core/Id.h"
#include "Core/Expr.h"
#include "Core/GraphEval.h"
#include "Core/Journal.h"
#include "Core/LayoutBuilder.h"
#include "ResType.h"
#include "TypeSpec.h"

#include <iostream>
#include <array>
#include <string>

BOOST_AUTO_TEST_SUITE(LexSuite)

int tokenToType(RezParser::token::yytokentype tok)
{
    return RezParser::by_type(tok).type_get();
}

#define CHECKSYM(TOKEN, TYPE, VAL)    \
    do {    \
        RezSymbol t = lex.nextToken();    \
        BOOST_CHECK_EQUAL(t.type_get(), tokenToType(TOKEN));    \
        if(t.type_get() == tokenToType(TOKEN))    \
            BOOST_CHECK_EQUAL(t.value.as<TYPE>(), VAL);    \
    } while(0)
#define CHECKSYM_(TOKEN)    \
    do {    \
        RezSymbol t = lex.nextToken();    \
        BOOST_CHECK_EQUAL(t.type_get(), tokenToType(TOKEN));    \
    } while(0)

BOOST_AUTO_TEST_CASE(moveBisonSymbol)
{
    // Bison 3.2 contains a bug in the move constructor for its symbol type.
    // It will crash when used.
    // Unfortunately, there is no copy constructor any more, so it's hard to avoid.
    std::string filename = "foo";
    yy::location loc(&filename, 0,0);
    auto sym = RezParser::make_INTLIT(42, loc);
    auto sym2 = std::move(sym);
}

BOOST_AUTO_TEST_CASE(moveRezSymbol)
{
    // This tests my workaround for the bison bug;
    // RezSymbol derives from bison's symbol type and reimplements all move constructors
    std::string filename = "foo";
    yy::location loc(&filename, 0,0);
    RezSymbol sym = RezParser::make_INTLIT(42, loc);
    auto sym2 = std::move(sym);
}


BOOST_AUTO_TEST_CASE(basicInt)
{
    RezWorld world;
    RezLexer lex(world, "test", "123 0x456 0xaBcd9\n");

    CHECKSYM(RezParser::token::INTLIT, int, 123);
    CHECKSYM(RezParser::token::INTLIT, int, 0x456);
    CHECKSYM(RezParser::token::INTLIT, int, 0xabcd9);
    CHECKSYM_((RezParser::token::yytokentype)0);
}

BOOST_AUTO_TEST_CASE(alternateHex)
{
    RezWorld world;
    RezLexer lex(world, "test", "$456 $aBcd9\n");

    CHECKSYM(RezParser::token::INTLIT, int, 0x456);
    CHECKSYM(RezParser::token::INTLIT, int, 0xabcd9);
    CHECKSYM_((RezParser::token::yytokentype)0);
}

BOOST_AUTO_TEST_CASE(noNewlineAtEOF)
{
    RezWorld world;
    RezLexer lex(world, "test", "123 456");
    CHECKSYM(RezParser::token::INTLIT, int, 123);
    CHECKSYM(RezParser::token::INTLIT, int, 456);
    CHECKSYM_((RezParser::token::yytokentype)0);
}

BOOST_AUTO_TEST_CASE(strings)
{
    RezWorld world;
    RezLexer lex(world, "test", R"rez(
        "Hello, world."
        "Foo \n"
        "\r Quux"
        "\001\002\003"
        "\0x42\0x43"
        "Blah \$5F"
    )rez" "\n");
    CHECKSYM(RezParser::token::STRINGLIT, std::string, "Hello, world.");
    CHECKSYM(RezParser::token::STRINGLIT, std::string, "Foo \n");
    CHECKSYM(RezParser::token::STRINGLIT, std::string, "\r Quux");
    CHECKSYM(RezParser::token::STRINGLIT, std::string, "\001\002\003");
    CHECKSYM(RezParser::token::STRINGLIT, std::string, "\x42\x43");
    CHECKSYM(RezParser::token::STRINGLIT, std::string, "Blah \x5F");
    CHECKSYM_((RezParser::token::yytokentype)0);
}

BOOST_AUTO_TEST_CASE(identifierSpellingIsPreserved)
{
    RezWorld world;
    RezLexer lex(world, "test", "MixedCase MiXeDcAsE\n");

    CHECKSYM(RezParser::token::IDENTIFIER, std::string, "MixedCase");
    CHECKSYM(RezParser::token::IDENTIFIER, std::string, "MiXeDcAsE");
    CHECKSYM_((RezParser::token::yytokentype)0);
}

BOOST_AUTO_TEST_CASE(keywordsRemainCaseInsensitive)
{
    RezWorld world;
    RezLexer lex(world, "test", "TYPE Integer wIdE\n");

    CHECKSYM_(RezParser::token::TYPE);
    CHECKSYM_(RezParser::token::INTEGER);
    CHECKSYM_(RezParser::token::WIDE);
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_AUTO_TEST_SUITE(CoreSuite)

struct TestTag;
struct OtherTag;
using TestId = Id<TestTag>;
using OtherId = Id<OtherTag>;

BOOST_AUTO_TEST_CASE(idIsTypedAndInvalidByDefault)
{
    TestId id;
    BOOST_CHECK(!id.valid());

    TestId one{1};
    BOOST_CHECK(one.valid());
    BOOST_CHECK_EQUAL(one.value, 1u);
    BOOST_CHECK(one == TestId{1});
    BOOST_CHECK(one != TestId{2});
}

BOOST_AUTO_TEST_CASE(arenaReturnsTypedIds)
{
    Arena<TestTag, int> arena;
    TestId a = arena.add(10);
    TestId b = arena.add(20);

    BOOST_CHECK_EQUAL(a.value, 0u);
    BOOST_CHECK_EQUAL(b.value, 1u);
    BOOST_CHECK_EQUAL(arena[a], 10);
    BOOST_CHECK_EQUAL(arena[b], 20);
    BOOST_CHECK_EQUAL(arena.size(), 2u);

    int sum = 0;
    arena.forEach([&](TestId id, int value) {
        BOOST_CHECK(id.valid());
        sum += value;
    });
    BOOST_CHECK_EQUAL(sum, 30);
}

BOOST_AUTO_TEST_CASE(arenaReserveAndSet)
{
    Arena<TestTag, std::string> arena;
    TestId a = arena.reserve();
    TestId b = arena.add("second");
    arena.set(a, "first");

    BOOST_CHECK_EQUAL(arena[a], "first");
    BOOST_CHECK_EQUAL(arena[b], "second");
}

BOOST_AUTO_TEST_CASE(rangeIndexesTypedIds)
{
    Range<TestId> range{TestId{3}, 3};
    BOOST_CHECK(!range.empty());
    BOOST_CHECK_EQUAL(range[0].value, 3u);
    BOOST_CHECK_EQUAL(range[1].value, 4u);
    BOOST_CHECK_EQUAL(range[2].value, 5u);

    Range<TestId> empty;
    BOOST_CHECK(empty.empty());
    BOOST_CHECK(empty.count == 0);
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_AUTO_TEST_SUITE(GraphSuite)

struct NoBits : BitSource
{
    std::int32_t readBits(std::int64_t, std::int32_t,
                          const yy::location&) override
    {
        throw std::logic_error("graph tests have no bit source");
    }
};

// A bit source that returns the same pattern for every read.
struct FixedBits : BitSource
{
    explicit FixedBits(std::int32_t value = 0) : value(value) {}

    std::int32_t readBits(std::int64_t, std::int32_t,
                          const yy::location&) override
    {
        return value;
    }

    std::int32_t value;
};

// A bit source over a byte buffer, for equations that scan content.
struct BufferBits : BitSource
{
    explicit BufferBits(std::string data) : data(std::move(data)) {}

    std::int32_t readBits(std::int64_t pos, std::int32_t width,
                          const yy::location&) override
    {
        std::uint64_t value = 0;
        for(std::int32_t i = 0; i < width; ++i)
        {
            std::uint64_t bit = static_cast<std::uint64_t>(pos + i);
            std::uint8_t byte =
                static_cast<std::uint8_t>(data[static_cast<std::size_t>(bit / 8)]);
            value = (value << 1) | ((byte >> (7 - bit % 8)) & 1);
        }
        return static_cast<std::int32_t>(value);
    }

    std::string data;
};

static void parseType(RezWorld& world, const std::string& source)
{
    RezLexer lexer(world, "test", source);
    RezParser parser(lexer, world);
    parser.parse();
    BOOST_REQUIRE(!world.hadErrors);
}

static const TypeDefinition& typeNamed(RezWorld& world, const char *name)
{
    auto it = world.getProgram().types.find(TypeSpec(ResType(name)));
    BOOST_REQUIRE(it != world.getProgram().types.end());
    return it->second;
}

// A bit source with one hidden dependency: it reports `dep` until it is known,
// the way RezBitSource reports an unresolved layout position.
struct DependentBits : BitSource
{
    explicit DependentBits(const ResourceInstance& inst) : inst(inst) {}

    std::int32_t readBits(std::int64_t, std::int32_t,
                          const yy::location& loc) override
    {
        if(inst.syms[dep].state != SymState::Known)
            throw UnknownValue("position is not determined", loc, dep);
        return 7;
    }

    const ResourceInstance& inst;
    SymId dep = noSym;
};

static SymId constantSym(Journal& journal, std::int32_t value)
{
    SymId out = journal.addSym(Sym{});
    journal.addEquation(CConstant{Value{value}}, {out}, yy::location());
    return out;
}

static SymId compSym(Journal& journal, EquationData data,
                     std::initializer_list<SymId> operands)
{
    SymId out = journal.addSym(Sym{});
    std::vector<SymId> all{out};
    all.insert(all.end(), operands.begin(), operands.end());
    journal.addEquation(std::move(data), all, yy::location());
    return out;
}

static NodeId testNode(ResourceInstance& inst, NodePayload payload)
{
    Node node{std::move(payload)};
    node.start = inst.syms.add(Sym{});
    return inst.nodes.add(std::move(node));
}

static void linkChildren(ResourceInstance& inst, NodeId parent,
                         const std::vector<NodeId>& children)
{
    if(!children.empty())
        inst.nodes[parent].start = inst.nodes[children.front()].start;
    inst.nodes[parent].children = inst.childIds.addRange(children);
    for(NodeId child : children)
        inst.nodes[child].parent = parent;
}

static void resolveSym(ResourceInstance& inst, Journal& journal, SymId id,
                       std::int32_t value)
{
    Sym sym = inst.syms[id];
    sym.state = SymState::Unknown;
    sym.value = Value{};
    journal.setSym(id, std::move(sym));
    journal.addEquation(CConstant{Value{value}}, {id}, yy::location());
}

static bool hasRangeCheck(const ResourceInstance& inst, SymId sym)
{
    for(IncidenceId id = inst.syms[sym].incidences; id.valid();
        id = inst.incidences[id].next)
    {
        const Equation& equation = inst.equations[inst.incidences[id].equation];
        if(std::get_if<CRange>(&equation.data))
            return true;
    }
    return false;
}

BOOST_AUTO_TEST_CASE(holeSizeStaysUnknownUntilResolved)
{
    ResourceInstance inst;
    Journal journal(inst);
    NoBits bits;
    GraphEvaluator graph(inst, bits, journal);

    SymId holeSize = journal.addSym(Sym{});
    NodeId hole = testNode(inst, ArrayElementsHoleData{});
    inst.nodes[hole].size = holeSize;

    graph.apply(journal.takePendingEquations());

    // Unknown on every query: it must not become Failed.
    BOOST_CHECK_THROW(graph.force(holeSize), UnknownValue);
    BOOST_CHECK_THROW(graph.force(holeSize), UnknownValue);

    resolveSym(inst, journal, holeSize, 16);
    graph.apply(journal.takePendingEquations());
    BOOST_CHECK_EQUAL(graph.forceInt(holeSize), 16);
}

BOOST_AUTO_TEST_CASE(applyDropsQueuedWorkAfterAFailure)
{
    ResourceInstance inst;
    Journal journal(inst);
    NoBits bits;
    GraphEvaluator graph(inst, bits, journal);

    // The batch is processed last-to-first. The last equation contradicts a
    // known value; the earlier one must not survive the abort in the worklist.
    SymId later = journal.addSym(Sym{});
    journal.addEquation(CConstant{Value{7}}, {later}, yy::location());

    SymId known = constantSym(journal, 1);
    journal.addEquation(CConstant{Value{2}}, {known}, yy::location());

    BOOST_CHECK_THROW(graph.apply(journal.takePendingEquations()), EvalError);

    // Nothing is left to evaluate, so `later` never becomes known.
    graph.apply({});
    BOOST_CHECK_THROW(graph.forceInt(later), UnknownValue);
}

BOOST_AUTO_TEST_CASE(unknownPropagatesThroughAdd)
{
    ResourceInstance inst;
    Journal journal(inst);
    NoBits bits;
    GraphEvaluator graph(inst, bits, journal);

    NodeId root = testNode(inst, SequenceData{});
    inst.root = root;

    NodeId field = testNode(inst, SequenceData{});
    SymId fieldSize = constantSym(journal, 8);
    inst.nodes[field].size = fieldSize;

    SymId holeSize = journal.addSym(Sym{});
    NodeId hole = testNode(inst, ArrayElementsHoleData{});
    inst.nodes[hole].size = holeSize;

    linkChildren(inst, root, {field, hole});
    SymId rootSize = compSym(journal, CBinary{BinOp::Add},
                             {fieldSize, holeSize});
    inst.nodes[root].size = rootSize;
    inst.rootSize = rootSize;

    graph.apply(journal.takePendingEquations());

    BOOST_CHECK_THROW(graph.sizeOf(root), UnknownValue);
    BOOST_CHECK_THROW(graph.sizeOf(root), UnknownValue);

    resolveSym(inst, journal, holeSize, 16);
    graph.apply(journal.takePendingEquations());
    BOOST_CHECK_EQUAL(graph.sizeOf(root), 24u);
}

BOOST_AUTO_TEST_CASE(boundariesAreSharedBetweenSiblings)
{
    RezWorld world;
    parseType(world, "type 'SIBL' { byte a; integer b; byte c; };");
    Program& program = world.getProgram();
    const TypeDefinition& type = typeNamed(world, "SIBL");

    ResourceInstance inst;
    inst.program = &program;
    Journal journal(inst);
    NoBits bits;
    GraphEvaluator graph(inst, bits, journal);

    LayoutBuilder builder(inst, journal);
    NodeId root = builder.build(type);
    graph.apply(journal.takePendingEquations());

    BOOST_REQUIRE_EQUAL(inst.nodes[root].children.count, 4u);
    NodeId a = inst.child(root, 0);
    NodeId b = inst.child(root, 1);
    NodeId c = inst.child(root, 2);
    NodeId padding = inst.child(root, 3);

    BOOST_CHECK_EQUAL(graph.startOf(a), 0u);
    BOOST_CHECK_EQUAL(graph.sizeOf(a), 8u);
    BOOST_CHECK_EQUAL(graph.startOf(b), 8u);
    BOOST_CHECK_EQUAL(graph.endOf(b), 24u);
    BOOST_CHECK_EQUAL(graph.startOf(c), 24u);
    BOOST_CHECK_EQUAL(graph.endOf(c), 32u);
    BOOST_CHECK_EQUAL(graph.sizeOf(root), 32u);

    // One boundary, one symbol. The implicit padding shares the root's end;
    // this schema is byte-aligned, so it is zero bits wide.
    BOOST_CHECK(inst.rootPadding == padding);
    BOOST_CHECK(inst.nodes[root].start == inst.nodes[a].start);
    BOOST_CHECK(inst.nodes[a].end == inst.nodes[b].start);
    BOOST_CHECK(inst.nodes[b].end == inst.nodes[c].start);
    BOOST_CHECK(inst.nodes[padding].start == inst.nodes[c].end);
    BOOST_CHECK(inst.nodes[padding].end == inst.nodes[root].end);
    BOOST_CHECK_EQUAL(graph.sizeOf(padding), 0u);
}

BOOST_AUTO_TEST_CASE(implicitPaddingFillsTheFinalByteInDeRez)
{
    RezWorld world;
    parseType(world, "type 'ANCH' { byte a; integer b; bitstring[4] c; };");
    Program& program = world.getProgram();
    const TypeDefinition& type = typeNamed(world, "ANCH");

    ResourceInstance inst;
    inst.program = &program;
    Journal journal(inst);
    NoBits bits;
    GraphEvaluator graph(inst, bits, journal);

    // 28 bits of content in a 32-bit resource: 4 bits of final-byte padding.
    LayoutBuilder builder(inst, journal, 32);
    NodeId root = builder.build(type);
    graph.apply(journal.takePendingEquations());

    NodeId c = inst.child(root, 2);

    // RootEnd is the root's end, as before the padding work: the implicit
    // padding node bridges the content end and the resource end.
    BOOST_CHECK(inst.rootEnd.valid());
    BOOST_CHECK(inst.nodes[root].end == inst.rootEnd);
    BOOST_CHECK_EQUAL(graph.forceInt(inst.rootEnd), 32);
    BOOST_CHECK_EQUAL(graph.sizeOf(root), 32u);
    BOOST_CHECK_EQUAL(graph.endOf(c), 28u);
    BOOST_CHECK_EQUAL(graph.startOf(inst.rootPadding), 28u);
    BOOST_CHECK_EQUAL(graph.sizeOf(inst.rootPadding), 4u);
}

BOOST_AUTO_TEST_CASE(noImplicitPaddingWhenTheEndIsByteAligned)
{
    RezWorld world;
    parseType(world, "type 'FLAT' { byte a; integer b; };");
    Program& program = world.getProgram();
    const TypeDefinition& type = typeNamed(world, "FLAT");

    ResourceInstance inst;
    inst.program = &program;
    Journal journal(inst);
    NoBits bits;
    GraphEvaluator graph(inst, bits, journal);

    // Three bytes of resource and three bytes of fields: the caller asserts
    // that no trailing align is needed.
    LayoutBuilder builder(inst, journal, 24, true);
    NodeId root = builder.build(type);
    graph.apply(journal.takePendingEquations());

    BOOST_CHECK(!inst.rootPadding.valid());
    BOOST_REQUIRE_EQUAL(inst.nodes[root].children.count, 2u);
    BOOST_CHECK(inst.nodes[root].end == inst.rootEnd);
    BOOST_CHECK_EQUAL(graph.sizeOf(root), 24u);
}

BOOST_AUTO_TEST_CASE(rangeCheckFailsWhenTheValueLeavesTheRange)
{
    ResourceInstance inst;
    Journal journal(inst);
    NoBits bits;
    GraphEvaluator graph(inst, bits, journal);

    // In range and unknown are both fine; a check derives nothing.
    SymId inside = constantSym(journal, 10);
    SymId unknown = journal.addSym(Sym{});
    journal.addEquation(CRange{0, 10}, {inside}, yy::location());
    journal.addEquation(CRange{0, 10}, {unknown}, yy::location());
    graph.apply(journal.takePendingEquations());
    BOOST_CHECK_EQUAL(graph.forceInt(inside), 10);
    BOOST_CHECK_THROW(graph.forceInt(unknown), UnknownValue);

    // The failure comes when the value appears, not when the check is added.
    resolveSym(inst, journal, unknown, 11);
    BOOST_CHECK_THROW(graph.apply(journal.takePendingEquations()), EvalError);

    // The lower bound is checked the same way.
    SymId negative = constantSym(journal, -1);
    journal.addEquation(CRange{0, 10}, {negative}, yy::location());
    BOOST_CHECK_THROW(graph.apply(journal.takePendingEquations()), EvalError);
}

BOOST_AUTO_TEST_CASE(sequenceSizeFollowsFromItsBoundaries)
{
    RezWorld world;
    parseType(world, "type 'PTSZ' { point; byte; };");
    Program& program = world.getProgram();
    const TypeDefinition& type = typeNamed(world, "PTSZ");

    ResourceInstance inst;
    inst.program = &program;
    Journal journal(inst);
    NoBits bits;
    GraphEvaluator graph(inst, bits, journal);

    // 2 * 16 bits for the point and 8 for the byte: five bytes, so the
    // implicit padding is zero.
    LayoutBuilder builder(inst, journal, 40);
    NodeId root = builder.build(type);
    graph.apply(journal.takePendingEquations());

    // The sequence has no equation of its own beyond `end = start + size`: its
    // children pin the end, and the size follows from the same relation.
    NodeId point = inst.child(root, 0);
    BOOST_CHECK_EQUAL(graph.endOf(point), 32u);
    BOOST_CHECK_EQUAL(graph.sizeOf(point), 32u);
}

BOOST_AUTO_TEST_CASE(everyInteriorBoundaryAndSizeIsBounded)
{
    RezWorld world;
    parseType(world, "type 'BNDS' { integer a; array { integer; }; };");
    Program& program = world.getProgram();
    const TypeDefinition& type = typeNamed(world, "BNDS");

    ResourceInstance inst;
    inst.program = &program;
    Journal journal(inst);
    NoBits bits;
    GraphEvaluator graph(inst, bits, journal);

    // 16 bits of content in an 8-byte resource; the rest is up to the hole.
    LayoutBuilder builder(inst, journal, 64);
    NodeId root = builder.build(type);
    graph.apply(journal.takePendingEquations());

    // Every size is bounded, and so is every boundary except the two resource
    // anchors, which are constants by construction.
    SymId rootStart = inst.nodes[root].start;
    SymId rootEnd = inst.nodes[root].end;
    int bounded = 0;
    inst.nodes.forEach(
        [&](NodeId, const Node& node)
        {
            for(SymId sym : {node.start, node.end, node.size})
            {
                if(!sym.valid() || sym == rootStart || sym == rootEnd)
                    continue;
                ++bounded;
                BOOST_CHECK(hasRangeCheck(inst, sym));
            }
        });
    BOOST_CHECK_GT(bounded, 0);
}

BOOST_AUTO_TEST_CASE(anArrayFieldIsOneNodeWithATailHole)
{
    RezWorld world;
    // Identifiers are case-insensitive but keep their spelling: the count is
    // registered under "Items" and a lookup may use any case.
    parseType(world, "type 'ARRY' { integer a; array Items { integer; }; };");
    Program& program = world.getProgram();
    const TypeDefinition& type = typeNamed(world, "ARRY");

    ResourceInstance inst;
    inst.program = &program;
    Journal journal(inst);
    NoBits bits;
    GraphEvaluator graph(inst, bits, journal);

    LayoutBuilder builder(inst, journal, 64);
    NodeId root = builder.build(type);
    graph.apply(journal.takePendingEquations());

    // One child for the array field, so the decoder's one-child-per-field rule
    // still holds; the third child is the implicit padding.
    BOOST_REQUIRE_EQUAL(inst.nodes[root].children.count, 3u);
    NodeId array = inst.child(root, 1);
    const auto *data = std::get_if<ArrayData>(&inst.nodes[array].payload);
    BOOST_REQUIRE(data);
    BOOST_CHECK(data->array.valid());
    BOOST_CHECK_EQUAL(std::get<ArrayField>(inst.field(data->array)).name,
                      "Items");
    BOOST_CHECK(inst.nodes[array].parent == root);

    // The tail is the array's only child and spans the whole extent, so its
    // size is the space still to realize.
    BOOST_REQUIRE_EQUAL(inst.nodes[array].children.count, 1u);
    NodeId tail = inst.child(array, 0);
    BOOST_CHECK(std::get_if<ArrayElementsHoleData>(&inst.nodes[tail].payload));
    BOOST_CHECK(inst.nodes[tail].parent == array);
    BOOST_CHECK(inst.nodes[tail].start == inst.nodes[array].start);
    BOOST_CHECK(inst.nodes[tail].end == inst.nodes[array].end);
    BOOST_CHECK_THROW(graph.sizeOf(tail), UnknownValue);

    // The tail is what the non-negative bound guards.
    BOOST_CHECK(hasRangeCheck(inst, inst.nodes[tail].size));

    // A named array is in the count table, and the table points at the array's
    // own count symbol, which nothing has decided yet.
    auto it = inst.counts.find({"items", {}});
    BOOST_REQUIRE(it != inst.counts.end());
    BOOST_CHECK(it->second == data->count);
    BOOST_CHECK_THROW(graph.forceInt(data->count), UnknownValue);
}

BOOST_AUTO_TEST_CASE(aDeclaredCountIsAFactBeforeTheMoves)
{
    RezWorld world;
    parseType(world, "type 'DCNT' { array items [2] { integer; }; };");
    Program& program = world.getProgram();
    const TypeDefinition& type = typeNamed(world, "DCNT");

    ResourceInstance inst;
    inst.program = &program;
    Journal journal(inst);
    NoBits bits;
    GraphEvaluator graph(inst, bits, journal);

    LayoutBuilder builder(inst, journal, 64);
    NodeId root = builder.build(type);
    graph.apply(journal.takePendingEquations());

    // The declared count is an equation on the array's count symbol, not a
    // number in the payload, so the decision that closes the array is forced.
    NodeId array = inst.child(root, 0);
    const auto& data = std::get<ArrayData>(inst.nodes[array].payload);
    BOOST_CHECK_EQUAL(graph.forceInt(data.count), 2);
}

BOOST_AUTO_TEST_CASE(anUnnamedArrayHasACountButNoTableEntry)
{
    RezWorld world;
    parseType(world, "type 'ANNM' { array { integer; }; };");
    Program& program = world.getProgram();
    const TypeDefinition& type = typeNamed(world, "ANNM");

    ResourceInstance inst;
    inst.program = &program;
    Journal journal(inst);
    NoBits bits;
    GraphEvaluator graph(inst, bits, journal);

    LayoutBuilder builder(inst, journal, 32);
    NodeId root = builder.build(type);
    graph.apply(journal.takePendingEquations());

    // Nothing can refer to an unnamed array, so only the node carries its
    // count.
    NodeId array = inst.child(root, 0);
    const auto *data = std::get_if<ArrayData>(&inst.nodes[array].payload);
    BOOST_REQUIRE(data);
    BOOST_CHECK(data->count.valid());
    BOOST_CHECK(inst.counts.empty());
}

BOOST_AUTO_TEST_CASE(identifierLookupsAreCaseInsensitive)
{
    RezWorld world;
    parseType(world,
              "type 'CASE' {"
              " integer MyValue = 7;"
              " integer = $$CountOf(ITEMS);"
              " array Items { integer = $$ArrayIndex(items); };"
              "SomeLabel:"
              " integer = SOMELABEL;"
              "};"
              "resource 'CASE' (1, PURGEABLE) { MYVALUE, { , } };");

    const Resources& resources = world.getResources();
    BOOST_REQUIRE_EQUAL(resources.countResources(), 1u);

    const Resource& resource = resources.resources.begin()->second;
    BOOST_CHECK_EQUAL(resource.getAttr(), 32);

    // The named-value reference (7), the forward count (2), the two array
    // indices, and the trailing label offset (64 bits).
    BOOST_CHECK_EQUAL(resource.getData(),
                      std::string("\x00\x07\x00\x02"
                                  "\x00\x01\x00\x02\x00\x40",
                                  10));
}

BOOST_AUTO_TEST_CASE(switchTagsMatchCaseInsensitively)
{
    RezWorld world;
    parseType(world,
              "type 'SWCH' {"
              " switch {"
              "  case FirstCase: integer = 1; integer Value;"
              "  case SecondCase: integer = 2; integer Value;"
              " };"
              "};"
              "resource 'SWCH' (1) { FIRSTCASE { 42 } };");

    const Resources& resources = world.getResources();
    BOOST_REQUIRE_EQUAL(resources.countResources(), 1u);

    const Resource& resource = resources.resources.begin()->second;
    BOOST_CHECK_EQUAL(resource.getData(),
                      std::string("\x00\x01\x00\x2A", 4));
}

BOOST_AUTO_TEST_CASE(rezLaysOutWithoutBounds)
{
    RezWorld world;
    parseType(world, "type 'RZNO' { integer a; point; };");
    Program& program = world.getProgram();
    const TypeDefinition& type = typeNamed(world, "RZNO");

    ResourceInstance inst;
    inst.program = &program;
    Journal journal(inst);
    NoBits bits;
    GraphEvaluator graph(inst, bits, journal);

    LayoutBuilder builder(inst, journal);
    builder.build(type);
    graph.apply(journal.takePendingEquations());

    // No resource size means no bounds: Rez lays out known positions.
    inst.nodes.forEach(
        [&](NodeId, const Node& node)
        {
            for(SymId sym : {node.start, node.end, node.size})
                if(sym.valid())
                    BOOST_CHECK(!hasRangeCheck(inst, sym));
        });
}

BOOST_AUTO_TEST_CASE(replacingAHoleDetachesIt)
{
    RezWorld world;
    parseType(world, "type 'SWCH' { switch { case a: integer = 1; }; };");
    Program& program = world.getProgram();
    const TypeDefinition& type = typeNamed(world, "SWCH");

    ResourceInstance inst;
    inst.program = &program;
    Journal journal(inst);
    NoBits bits;
    GraphEvaluator graph(inst, bits, journal);

    LayoutBuilder builder(inst, journal, 16);
    NodeId root = builder.build(type);
    NodeId hole = inst.child(root, 0);
    BOOST_REQUIRE(inst.nodes[hole].parent == root);

    // Copy the boundaries before instantiating: node allocation reallocates the
    // arena.
    SymId start = inst.nodes[hole].start;
    SymId end = inst.nodes[hole].end;
    FieldId fieldId = std::get<SwitchHoleData>(inst.nodes[hole].payload).sw;
    const SwitchField& field = std::get<SwitchField>(inst.field(fieldId));

    journal.checkpoint();
    NodeId replacement = builder.instantiateSwitchCase(field, 0, start, end);
    replaceChild(inst, journal, root, hole, replacement);

    // A stale choice is recognised by the hole no longer having a parent.
    BOOST_CHECK(!inst.nodes[hole].parent.valid());
    BOOST_CHECK(inst.nodes[replacement].parent == root);

    journal.rollback();
    BOOST_CHECK(inst.nodes[hole].parent == root);
}

BOOST_AUTO_TEST_CASE(replacingAHoleWithTwoNodesKeepsTheOrder)
{
    ResourceInstance inst;
    Journal journal(inst);

    NodeId parent = journal.addNode(Node{SequenceData{}});
    NodeId first = journal.addNode(Node{SequenceData{}});
    NodeId hole = journal.addNode(Node{ArrayElementsHoleData{}});
    NodeId last = journal.addNode(Node{SequenceData{}});

    std::array<NodeId, 3> initial{first, hole, last};
    Node parentNode = inst.nodes[parent];
    parentNode.children = journal.addChildIds(initial);
    journal.setNode(parent, std::move(parentNode));
    for(NodeId child : initial)
    {
        Node node = inst.nodes[child];
        node.parent = parent;
        journal.setNode(child, std::move(node));
    }

    journal.checkpoint();
    NodeId a = journal.addNode(Node{SequenceData{}});
    NodeId b = journal.addNode(Node{SequenceData{}});
    std::array<NodeId, 2> replacements{a, b};
    replaceChild(inst, journal, parent, hole, replacements);

    // Two nodes take the hole's place, in the order they were given.
    BOOST_REQUIRE_EQUAL(inst.nodes[parent].children.count, 4u);
    BOOST_CHECK(inst.child(parent, 0) == first);
    BOOST_CHECK(inst.child(parent, 1) == a);
    BOOST_CHECK(inst.child(parent, 2) == b);
    BOOST_CHECK(inst.child(parent, 3) == last);
    BOOST_CHECK(!inst.nodes[hole].parent.valid());
    BOOST_CHECK(inst.nodes[a].parent == parent);
    BOOST_CHECK(inst.nodes[b].parent == parent);

    journal.rollback();
    BOOST_REQUIRE_EQUAL(inst.nodes[parent].children.count, 3u);
    BOOST_CHECK(inst.child(parent, 1) == hole);
    BOOST_CHECK(inst.nodes[hole].parent == parent);
}

BOOST_AUTO_TEST_CASE(anArrayElementGetsItsSubscriptAndBoundaries)
{
    RezWorld world;
    parseType(world,
              "type 'ELEM' { array items { tag: integer = "
              "$$ArrayIndex(items) * 1000; }; };");
    Program& program = world.getProgram();
    const TypeDefinition& type = typeNamed(world, "ELEM");

    ResourceInstance inst;
    inst.program = &program;
    Journal journal(inst);
    // Every read sees 3000, the value the third element should hold.
    FixedBits bits(3000);
    GraphEvaluator graph(inst, bits, journal);

    LayoutBuilder builder(inst, journal, 64);
    NodeId root = builder.build(type);
    graph.apply(journal.takePendingEquations());

    NodeId array = inst.child(root, 0);
    const auto& data = std::get<ArrayData>(inst.nodes[array].payload);
    SymId start = inst.nodes[array].start;

    NodeId element = builder.instantiateArrayElement(data.array, 3, start);
    graph.apply(journal.takePendingEquations());

    // An element is a sequence on the given start and a fresh trailing
    // boundary; the tail will be moved onto that boundary.
    BOOST_CHECK(std::get_if<SequenceData>(&inst.nodes[element].payload));
    BOOST_CHECK(inst.nodes[element].start == start);
    BOOST_CHECK(inst.nodes[element].end != start);
    BOOST_CHECK_EQUAL(graph.sizeOf(element), 16u);

    // The subscript is the element's one-based position: $$ArrayIndex lowers to
    // it, and the label is keyed under the same path.
    NodeId field = inst.child(element, 1);
    const auto& intField = std::get<IntFieldData>(inst.nodes[field].payload);
    BOOST_CHECK_EQUAL(graph.forceInt(intField.value), 3000);
    BOOST_CHECK(inst.labels.find({"tag", {3}}) != inst.labels.end());
}

BOOST_AUTO_TEST_CASE(schemaValuedFieldIsAlsoReadFromTheResource)
{
    RezWorld world;
    parseType(world, "type 'CNST' { integer = 5; };");
    Program& program = world.getProgram();
    const TypeDefinition& type = typeNamed(world, "CNST");

    ResourceInstance inst;
    inst.program = &program;
    Journal journal(inst);
    FixedBits bits(5);
    GraphEvaluator graph(inst, bits, journal);

    // DeRez mode: a root end is anchored, and the field value is checked
    // against the resource.
    LayoutBuilder builder(inst, journal, 16);
    NodeId root = builder.build(type);
    graph.apply(journal.takePendingEquations());

    NodeId field = inst.child(root, 0);
    const auto& data = std::get<IntFieldData>(inst.nodes[field].payload);
    BOOST_REQUIRE(data.value.valid());

    // One incidence is the schema expression, one is the field-value relation;
    // the resource read is attached to the stored sym instead.
    std::uint32_t incidences = 0;
    for(IncidenceId incidence = inst.syms[data.value].incidences;
        incidence.valid(); incidence = inst.incidences[incidence].next)
        ++incidences;
    BOOST_CHECK_EQUAL(incidences, 2u);

    // The field's value sym stays the schema value.
    BOOST_CHECK_EQUAL(graph.forceInt(data.value), 5);

    // The stored sym is the folded value and agrees with the resource.
    SymId stored = noSym;
    for(IncidenceId incidence = inst.syms[data.value].incidences;
        incidence.valid(); incidence = inst.incidences[incidence].next)
    {
        const Equation& equation =
            inst.equations[inst.incidences[incidence].equation];
        if(std::get_if<CFieldValue>(&equation.data))
            stored = inst.operands[equation.operands[0]];
    }
    BOOST_REQUIRE(stored.valid());
    BOOST_CHECK_EQUAL(graph.forceInt(stored), 5);
}

BOOST_AUTO_TEST_CASE(schemaValuedFieldRejectsAResourceMismatch)
{
    RezWorld world;
    parseType(world, "type 'CNST' { integer = 5; };");
    Program& program = world.getProgram();
    const TypeDefinition& type = typeNamed(world, "CNST");

    ResourceInstance inst;
    inst.program = &program;
    Journal journal(inst);
    FixedBits bits(6);
    GraphEvaluator graph(inst, bits, journal);

    LayoutBuilder builder(inst, journal, 16);
    builder.build(type);

    // The mismatch surfaces during propagation, before any data tree exists.
    BOOST_CHECK_THROW(graph.apply(journal.takePendingEquations()), EvalError);
}

BOOST_AUTO_TEST_CASE(aKnownValueIsCheckedAgainstEveryProducer)
{
    ResourceInstance inst;
    Journal journal(inst);
    NoBits bits;
    GraphEvaluator graph(inst, bits, journal);

    // A second literal for an already-known sym contradicts the first.
    SymId value = constantSym(journal, 1);
    journal.addEquation(CConstant{Value{2}}, {value}, yy::location());

    BOOST_CHECK_THROW(graph.apply(journal.takePendingEquations()), EvalError);
}

BOOST_AUTO_TEST_CASE(aForwardEquationIsCheckedAgainstAKnownResult)
{
    ResourceInstance inst;
    Journal journal(inst);
    NoBits bits;
    GraphEvaluator graph(inst, bits, journal);

    SymId a = constantSym(journal, 1);
    SymId b = constantSym(journal, 2);

    SymId consistent = constantSym(journal, 3);
    journal.addEquation(CBinary{BinOp::Add}, {consistent, a, b},
                        yy::location());
    graph.apply(journal.takePendingEquations());
    BOOST_CHECK_EQUAL(graph.forceInt(consistent), 3);

    // The same relation with a result that does not hold.
    SymId wrong = constantSym(journal, 4);
    journal.addEquation(CBinary{BinOp::Add}, {wrong, a, b}, yy::location());
    BOOST_CHECK_THROW(graph.apply(journal.takePendingEquations()), EvalError);
}

BOOST_AUTO_TEST_CASE(binaryAndUnaryEquationsAreInvertible)
{
    ResourceInstance inst;
    Journal journal(inst);
    NoBits bits;
    GraphEvaluator graph(inst, bits, journal);

    // out = a + b, solving for each operand in turn.
    SymId addA = journal.addSym(Sym{});
    journal.addEquation(CBinary{BinOp::Add},
                        {constantSym(journal, 7), addA,
                         constantSym(journal, 3)},
                        yy::location());
    SymId addB = journal.addSym(Sym{});
    journal.addEquation(CBinary{BinOp::Add},
                        {constantSym(journal, 7), constantSym(journal, 4),
                         addB},
                        yy::location());

    // out = a - b, solving for each operand in turn.
    SymId subA = journal.addSym(Sym{});
    journal.addEquation(CBinary{BinOp::Sub},
                        {constantSym(journal, 2), subA,
                         constantSym(journal, 5)},
                        yy::location());
    SymId subB = journal.addSym(Sym{});
    journal.addEquation(CBinary{BinOp::Sub},
                        {constantSym(journal, 2), constantSym(journal, 5),
                         subB},
                        yy::location());

    // out = op a, solving for a. Both operations are involutions.
    SymId negated = journal.addSym(Sym{});
    journal.addEquation(CUnary{UnOp::Neg}, {constantSym(journal, 9), negated},
                        yy::location());
    SymId complemented = journal.addSym(Sym{});
    journal.addEquation(CUnary{UnOp::Complement},
                        {constantSym(journal, 0), complemented},
                        yy::location());

    graph.apply(journal.takePendingEquations());

    BOOST_CHECK_EQUAL(graph.forceInt(addA), 4);      // 7 - 3
    BOOST_CHECK_EQUAL(graph.forceInt(addB), 3);      // 7 - 4
    BOOST_CHECK_EQUAL(graph.forceInt(subA), 7);      // 2 + 5
    BOOST_CHECK_EQUAL(graph.forceInt(subB), 3);      // 5 - 2
    BOOST_CHECK_EQUAL(graph.forceInt(negated), -9);  // -9
    BOOST_CHECK_EQUAL(graph.forceInt(complemented), -1); // ~0
}

BOOST_AUTO_TEST_CASE(multiplicationIsInvertibleOnlyForExactProducts)
{
    ResourceInstance inst;
    Journal journal(inst);
    NoBits bits;
    GraphEvaluator graph(inst, bits, journal);

    // 6 = a * 3 and 6 = 2 * b.
    SymId a = journal.addSym(Sym{});
    journal.addEquation(CBinary{BinOp::Mul},
                        {constantSym(journal, 6), a, constantSym(journal, 3)},
                        yy::location());
    SymId b = journal.addSym(Sym{});
    journal.addEquation(CBinary{BinOp::Mul},
                        {constantSym(journal, 6), constantSym(journal, 2), b},
                        yy::location());

    // 5 is not a multiple of 2: no factor is derived.
    SymId inexact = journal.addSym(Sym{});
    journal.addEquation(CBinary{BinOp::Mul},
                        {constantSym(journal, 5), inexact,
                         constantSym(journal, 2)},
                        yy::location());

    // A zero factor does not determine the other one.
    SymId arbitrary = journal.addSym(Sym{});
    journal.addEquation(CBinary{BinOp::Mul},
                        {constantSym(journal, 0), arbitrary,
                         constantSym(journal, 0)},
                        yy::location());

    graph.apply(journal.takePendingEquations());

    BOOST_CHECK_EQUAL(graph.forceInt(a), 2);
    BOOST_CHECK_EQUAL(graph.forceInt(b), 3);
    BOOST_CHECK_THROW(graph.forceInt(inexact), UnknownValue);
    BOOST_CHECK_THROW(graph.forceInt(arbitrary), UnknownValue);
}

BOOST_AUTO_TEST_CASE(divisionInvertsOnlyTheDividend)
{
    ResourceInstance inst;
    Journal journal(inst);
    NoBits bits;
    GraphEvaluator graph(inst, bits, journal);

    // 3 = a / 2: the dividend follows from the quotient and the divisor.
    SymId dividend = journal.addSym(Sym{});
    journal.addEquation(CBinary{BinOp::Div},
                        {constantSym(journal, 3), dividend,
                         constantSym(journal, 2)},
                        yy::location());

    // The divisor never follows: many values produce the same quotient.
    SymId divisor = journal.addSym(Sym{});
    journal.addEquation(CBinary{BinOp::Div},
                        {constantSym(journal, 3), constantSym(journal, 7),
                         divisor},
                        yy::location());

    // Division by zero determines nothing.
    SymId zeroDivisor = journal.addSym(Sym{});
    journal.addEquation(CBinary{BinOp::Div},
                        {constantSym(journal, 3), zeroDivisor,
                         constantSym(journal, 0)},
                        yy::location());

    // A known dividend is never replaced by the guess: truncation means
    // `a / 2 == 3` holds for 6 and 7 alike. The dividend is settled before the
    // equation is added, and evaluation order is LIFO, so this cannot be
    // confused with the unknown case.
    SymId truncated = journal.addSym(Sym{});
    resolveSym(inst, journal, truncated, 7);
    graph.apply(journal.takePendingEquations());
    journal.addEquation(CBinary{BinOp::Div},
                        {constantSym(journal, 3), truncated,
                         constantSym(journal, 2)},
                        yy::location());
    graph.apply(journal.takePendingEquations());

    BOOST_CHECK_EQUAL(graph.forceInt(dividend), 6);
    BOOST_CHECK_THROW(graph.forceInt(divisor), UnknownValue);
    BOOST_CHECK_THROW(graph.forceInt(zeroDivisor), UnknownValue);
    BOOST_CHECK_EQUAL(graph.forceInt(truncated), 7);
}

BOOST_AUTO_TEST_CASE(fieldValueUnfoldsTheStoredPattern)
{
    ResourceInstance inst;
    Journal journal(inst);
    NoBits bits;
    GraphEvaluator graph(inst, bits, journal);

    // Peeking a byte holding 0xFF sign-extends to -1.
    SymId stored = constantSym(journal, -1);
    SymId width = constantSym(journal, 8);

    SymId signedValue = journal.addSym(Sym{});
    journal.addEquation(CFieldValue{false}, {stored, signedValue, width},
                        yy::location());
    SymId unsignedValue = journal.addSym(Sym{});
    journal.addEquation(CFieldValue{true}, {stored, unsignedValue, width},
                        yy::location());

    graph.apply(journal.takePendingEquations());

    BOOST_CHECK_EQUAL(graph.forceInt(signedValue), -1);
    BOOST_CHECK_EQUAL(graph.forceInt(unsignedValue), 255);
}

BOOST_AUTO_TEST_CASE(declaredStringSizeValidatesTheWidth)
{
    ResourceInstance inst;
    Journal journal(inst);
    NoBits bits;
    GraphEvaluator graph(inst, bits, journal);

    SymId width = constantSym(journal, 3);
    SymId size = compSym(journal, CDeclaredStringSize{SimpleType::String},
                         {width});
    graph.apply(journal.takePendingEquations());
    BOOST_CHECK_EQUAL(graph.forceInt(size), std::int32_t{24});

    // Validation lives in the size equation now that the declared width is
    // used directly.
    SymId negative = constantSym(journal, -1);
    compSym(journal, CDeclaredStringSize{SimpleType::String}, {negative});

    // The error belongs to the equation, so it surfaces during propagation
    // instead of being recorded on a sym.
    BOOST_CHECK_THROW(graph.apply(journal.takePendingEquations()), EvalError);
}

BOOST_AUTO_TEST_CASE(prefixedStringSizeReadsThePrefix)
{
    ResourceInstance inst;
    Journal journal(inst);
    FixedBits bits(3);
    GraphEvaluator graph(inst, bits, journal);

    SymId start = constantSym(journal, 0);
    SymId pstring = compSym(journal, CPrefixedStringSize{SimpleType::PString},
                            {start});
    SymId wstring = compSym(journal, CPrefixedStringSize{SimpleType::WString},
                            {start});

    graph.apply(journal.takePendingEquations());

    BOOST_CHECK_EQUAL(graph.forceInt(pstring), 32);   // 1 prefix + 3 bytes
    BOOST_CHECK_EQUAL(graph.forceInt(wstring), 40);   // 2 prefix + 3 bytes
}

BOOST_AUTO_TEST_CASE(scannedStringSizeStopsAtTheTerminator)
{
    ResourceInstance inst;
    Journal journal(inst);
    BufferBits bits(std::string("ab\0cd", 5));
    GraphEvaluator graph(inst, bits, journal);

    SymId start = constantSym(journal, 0);
    SymId size = compSym(journal, CScannedStringSize{40}, {start});

    graph.apply(journal.takePendingEquations());

    // The field ends right after the first NUL: "ab" plus the terminator.
    BOOST_CHECK_EQUAL(graph.forceInt(size), 24);
}

BOOST_AUTO_TEST_CASE(scannedStringSizeNeedsATerminator)
{
    ResourceInstance inst;
    Journal journal(inst);
    BufferBits bits(std::string("abc", 3));
    GraphEvaluator graph(inst, bits, journal);

    SymId start = constantSym(journal, 0);
    compSym(journal, CScannedStringSize{24}, {start});

    BOOST_CHECK_THROW(graph.apply(journal.takePendingEquations()), EvalError);
}

BOOST_AUTO_TEST_CASE(peekDependsOnTheSymThatBlockedIt)
{
    ResourceInstance inst;
    Journal journal(inst);

    SymId dep = journal.addSym(Sym{});
    DependentBits bits(inst);
    bits.dep = dep;
    GraphEvaluator graph(inst, bits, journal);

    SymId address = constantSym(journal, 0);
    SymId offset = constantSym(journal, 0);
    SymId width = constantSym(journal, 8);
    SymId peek = journal.addSym(Sym{});
    journal.addEquation(CPeek{}, {peek, address, offset, width},
                        yy::location());

    // The peek has all its operands but cannot read: the bit source reports
    // `dep`, which the evaluator records as a dependency.
    graph.apply(journal.takePendingEquations());
    BOOST_CHECK(inst.syms[peek].state == SymState::Unknown);

    // Making `dep` known retries the peek through that incidence.
    resolveSym(inst, journal, dep, 1);
    graph.apply(journal.takePendingEquations());
    BOOST_CHECK_EQUAL(graph.forceInt(peek), 7);
}

BOOST_AUTO_TEST_CASE(selfReferentialStringWidthStalls)
{
    ResourceInstance inst;
    Journal journal(inst);
    NoBits bits;
    GraphEvaluator graph(inst, bits, journal);

    SymId valueSym = journal.addSym(Sym{});
    journal.addEquation(CConstant{Value{std::string("hello")}}, {valueSym},
                        yy::location());

    // width = width + width: a cycle. Propagation has no stack, so it simply
    // stalls. The Rez driver recognises the stall after the graph settles and
    // falls back to the content length; the graph itself reports unknown.
    SymId width = journal.addSym(Sym{});
    journal.addEquation(CBinary{BinOp::Add}, {width, width, width},
                        yy::location());

    NodeId node = testNode(inst,
        StringFieldData{SimpleType::String, 0, valueSym, width});
    inst.nodes[node].size =
        compSym(journal, CDeclaredStringSize{SimpleType::String}, {width});

    graph.apply(journal.takePendingEquations());

    BOOST_CHECK(inst.syms[width].state == SymState::Unknown);
    BOOST_CHECK_THROW(graph.force(width), UnknownValue);
    BOOST_CHECK_THROW(graph.sizeOf(node), UnknownValue);
    BOOST_CHECK_THROW(graph.prepareString(node), UnknownValue);
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_AUTO_TEST_SUITE(JournalSuite)

BOOST_AUTO_TEST_CASE(rollbackTruncatesAllocations)
{
    ResourceInstance inst;
    Journal journal(inst);

    NodeId before = journal.addNode(Node{SequenceData{}});
    Sym sym;
    journal.addSym(std::move(sym));

    journal.checkpoint();
    journal.addNode(Node{SequenceData{}});
    Sym secondSym;
    journal.addSym(std::move(secondSym));
    std::vector<NodeId> children{before};
    journal.addChildIds(children);
    BOOST_CHECK_EQUAL(inst.nodes.size(), 2u);
    BOOST_CHECK_EQUAL(inst.syms.size(), 2u);
    BOOST_CHECK_EQUAL(inst.childIds.size(), 1u);

    journal.rollback();
    BOOST_CHECK_EQUAL(inst.nodes.size(), 1u);
    BOOST_CHECK_EQUAL(inst.syms.size(), 1u);
    BOOST_CHECK_EQUAL(inst.childIds.size(), 0u);
    BOOST_CHECK(inst.nodes[before].payload.index() == 0u);
}

BOOST_AUTO_TEST_CASE(rollbackTruncatesEquationsAndIncidences)
{
    ResourceInstance inst;
    Journal journal(inst);

    SymId out = journal.addSym(Sym{});
    SymId in = journal.addSym(Sym{});

    journal.checkpoint();
    journal.addEquation(CBinary{BinOp::Add}, {out, in, in}, yy::location());
    BOOST_CHECK_EQUAL(inst.equations.size(), 1u);
    BOOST_CHECK_EQUAL(inst.incidences.size(), 3u);
    BOOST_CHECK_EQUAL(inst.operands.size(), 3u);
    BOOST_CHECK(inst.syms[out].incidences.valid());
    BOOST_CHECK(inst.syms[in].incidences.valid());

    journal.rollback();
    BOOST_CHECK_EQUAL(inst.equations.size(), 0u);
    BOOST_CHECK_EQUAL(inst.incidences.size(), 0u);
    BOOST_CHECK_EQUAL(inst.operands.size(), 0u);
    BOOST_CHECK(!inst.syms[out].incidences.valid());
    BOOST_CHECK(!inst.syms[in].incidences.valid());
}

BOOST_AUTO_TEST_CASE(rollbackDoesNotResurrectTakenPendingWork)
{
    ResourceInstance inst;
    Journal journal(inst);

    journal.checkpoint();
    SymId out = journal.addSym(Sym{});
    journal.addEquation(CConstant{Value{1}}, {out}, yy::location());
    BOOST_REQUIRE(!journal.pendingEquations().empty());

    // The evaluator takes the list; rollback must not grow it back with
    // default-constructed (invalid) equation ids.
    journal.takePendingEquations();
    journal.rollback();
    BOOST_CHECK(journal.pendingEquations().empty());
}

BOOST_AUTO_TEST_CASE(rollbackRestoresObjectsAndTables)
{
    ResourceInstance inst;
    Journal journal(inst);

    NodeId node = journal.addNode(Node{SequenceData{}});
    Sym symState;
    SymId sym = journal.addSym(std::move(symState));
    LabelKey key{"label", {}};
    SymId count = journal.addSym(Sym{});

    journal.checkpoint();

    Sym changed = inst.syms[sym];
    changed.state = SymState::Known;
    changed.value = Value{std::int32_t{7}};
    journal.setSym(sym, std::move(changed));

    Node changedNode = inst.nodes[node];
    changedNode.children.count = 3;
    journal.setNode(node, std::move(changedNode));

    journal.setLabel(key, node);
    journal.setCount(key, count);

    journal.rollback();

    BOOST_CHECK(inst.syms[sym].state == SymState::Unknown);
    BOOST_CHECK_EQUAL(inst.nodes[node].children.count, 0u);
    BOOST_CHECK(inst.labels.empty());
    BOOST_CHECK(inst.counts.empty());
}

BOOST_AUTO_TEST_CASE(rollbackRestoresOverwrittenLabel)
{
    ResourceInstance inst;
    Journal journal(inst);

    NodeId first = journal.addNode(Node{SequenceData{}});
    NodeId second = journal.addNode(Node{SequenceData{}});
    LabelKey key{"x", {}};

    journal.setLabel(key, first);
    journal.checkpoint();
    journal.setLabel(key, second);
    BOOST_CHECK(inst.labels[key] == second);

    journal.rollback();
    BOOST_CHECK(inst.labels[key] == first);
}

BOOST_AUTO_TEST_CASE(nestedCheckpoints)
{
    ResourceInstance inst;
    Journal journal(inst);

    journal.addNode(Node{SequenceData{}});
    journal.checkpoint();
    journal.addNode(Node{SequenceData{}});
    journal.checkpoint();
    journal.addNode(Node{SequenceData{}});
    BOOST_CHECK_EQUAL(inst.nodes.size(), 3u);

    journal.rollback();
    BOOST_CHECK_EQUAL(inst.nodes.size(), 2u);

    journal.rollback();
    BOOST_CHECK_EQUAL(inst.nodes.size(), 1u);
}

BOOST_AUTO_TEST_SUITE_END()
