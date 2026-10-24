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

#include <iostream>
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

static const Equation& equationOf(const ResourceInstance& inst, SymId sym)
{
    IncidenceId incidence = inst.syms[sym].incidences;
    BOOST_REQUIRE(incidence.valid());
    return inst.equations[inst.incidences[incidence].equation];
}

static NodeId testNode(ResourceInstance& inst, NodePayload payload)
{
    Node node{std::move(payload)};
    return inst.nodes.add(std::move(node));
}

static void linkChildren(ResourceInstance& inst, NodeId parent,
                         const std::vector<NodeId>& children)
{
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

BOOST_AUTO_TEST_CASE(holeSizeStaysUnknownUntilResolved)
{
    ResourceInstance inst;
    Journal journal(inst);
    NoBits bits;
    GraphEvaluator graph(inst, bits, journal);

    SymId holeSize = journal.addSym(Sym{});
    NodeId hole = testNode(inst, ArrayElementsHoleData{});
    inst.nodes[hole].size = holeSize;

    // Unknown on every force: it must not become Failed.
    BOOST_CHECK_THROW(graph.force(holeSize), UnknownValue);
    BOOST_CHECK_THROW(graph.force(holeSize), UnknownValue);

    resolveSym(inst, journal, holeSize, 16);
    BOOST_CHECK_EQUAL(graph.forceInt(holeSize), 16);
}

BOOST_AUTO_TEST_CASE(unknownPropagatesThroughSum)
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
    SymId rootSize = compSym(journal, CSum{}, {fieldSize, holeSize});
    inst.nodes[root].size = rootSize;
    inst.rootSize = rootSize;

    BOOST_CHECK_THROW(graph.sizeOf(root), UnknownValue);
    BOOST_CHECK_THROW(graph.sizeOf(root), UnknownValue);

    resolveSym(inst, journal, holeSize, 16);
    BOOST_CHECK_EQUAL(graph.sizeOf(root), 24u);
}

BOOST_AUTO_TEST_CASE(endPositionsDeriveFromRightAnchor)
{
    ResourceInstance inst;
    Journal journal(inst);
    NoBits bits;
    GraphEvaluator graph(inst, bits, journal);

    NodeId root = testNode(inst, SequenceData{});
    inst.root = root;

    NodeId a = testNode(inst, SequenceData{});
    NodeId b = testNode(inst, SequenceData{});
    NodeId c = testNode(inst, SequenceData{});
    SymId aSize = constantSym(journal, 8);
    SymId bSize = constantSym(journal, 16);
    SymId cSize = constantSym(journal, 8);
    inst.nodes[a].size = aSize;
    inst.nodes[b].size = bSize;
    inst.nodes[c].size = cSize;
    linkChildren(inst, root, {a, b, c});

    inst.nodes[root].size = compSym(journal, CSum{}, {aSize, bSize, cSize});
    inst.rootSize = inst.nodes[root].size;
    inst.rootEnd = constantSym(journal, 32);

    SymId rootStart = constantSym(journal, 0);
    inst.nodes[root].start = rootStart;
    inst.nodes[a].start = compSym(journal, CStart{}, {rootStart});
    inst.nodes[b].start = compSym(journal, CStart{}, {rootStart, aSize});
    inst.nodes[c].start = compSym(journal, CStart{}, {rootStart, aSize, bSize});

    SymId rootEnd = compSym(journal, CEnd{}, {inst.rootEnd});
    inst.nodes[root].end = rootEnd;
    inst.nodes[a].end = compSym(journal, CEnd{}, {rootEnd, bSize, cSize});
    inst.nodes[b].end = compSym(journal, CEnd{}, {rootEnd, cSize});
    inst.nodes[c].end = compSym(journal, CEnd{}, {rootEnd});

    BOOST_CHECK_EQUAL(graph.startOf(root), 0u);
    BOOST_CHECK_EQUAL(graph.endOf(root), 32u);
    BOOST_CHECK_EQUAL(graph.startOf(a), 0u);
    BOOST_CHECK_EQUAL(graph.endOf(a), 8u);
    BOOST_CHECK_EQUAL(graph.startOf(b), 8u);
    BOOST_CHECK_EQUAL(graph.endOf(b), 24u);
    BOOST_CHECK_EQUAL(graph.startOf(c), 24u);
    BOOST_CHECK_EQUAL(graph.endOf(c), 32u);

    for(NodeId node : {a, b, c})
        BOOST_CHECK_EQUAL(graph.endOf(node) - graph.startOf(node),
                          graph.sizeOf(node));

    SymId startFromEnd = compSym(journal, CStartFromEnd{},
                                 {inst.nodes[c].end, cSize});
    BOOST_CHECK_EQUAL(graph.forceInt(startFromEnd), std::int32_t{24});
}

BOOST_AUTO_TEST_CASE(positionFallsBackToEnd)
{
    ResourceInstance inst;
    Journal journal(inst);
    NoBits bits;
    GraphEvaluator graph(inst, bits, journal);

    NodeId root = testNode(inst, SequenceData{});
    inst.root = root;

    SymId holeSize = journal.addSym(Sym{});
    NodeId hole = testNode(inst, ArrayElementsHoleData{});
    inst.nodes[hole].size = holeSize;

    NodeId label = testNode(inst, LabelData{});
    SymId labelSize = constantSym(journal, 0);
    inst.nodes[label].size = labelSize;

    NodeId tail = testNode(inst, SequenceData{});
    SymId tailSize = constantSym(journal, 8);
    inst.nodes[tail].size = tailSize;

    linkChildren(inst, root, {hole, label, tail});
    inst.nodes[root].size = compSym(journal, CSum{}, {holeSize, labelSize, tailSize});
    inst.rootSize = inst.nodes[root].size;
    inst.rootEnd = constantSym(journal, 12);

    SymId rootStart = constantSym(journal, 0);
    inst.nodes[root].start = rootStart;
    inst.nodes[hole].start = compSym(journal, CStart{}, {rootStart});
    inst.nodes[label].start = compSym(journal, CStart{}, {rootStart, holeSize});
    inst.nodes[tail].start = compSym(journal, CStart{},
                                    {rootStart, holeSize, labelSize});

    SymId rootEnd = compSym(journal, CEnd{}, {inst.rootEnd});
    inst.nodes[root].end = rootEnd;
    inst.nodes[hole].end = compSym(journal, CEnd{}, {rootEnd, labelSize, tailSize});
    inst.nodes[label].end = compSym(journal, CEnd{}, {rootEnd, tailSize});
    inst.nodes[tail].end = compSym(journal, CEnd{}, {rootEnd});

    SymId labelPosition = compSym(journal, CPosition{},
                                 {inst.nodes[label].start, inst.nodes[label].end});

    // start(label) crosses the unresolved hole; end(label) is anchored.
    BOOST_CHECK_THROW(graph.startOf(label), UnknownValue);
    BOOST_CHECK_EQUAL(graph.endOf(label), 4u);
    BOOST_CHECK_EQUAL(graph.forceInt(labelPosition), std::int32_t{4});

    // Resolving the hole makes both derivations agree.
    resolveSym(inst, journal, holeSize, 4);
    BOOST_CHECK_EQUAL(graph.startOf(label), 4u);
    BOOST_CHECK_EQUAL(graph.endOf(label), 4u);
    BOOST_CHECK_EQUAL(graph.sizeOf(root), 12u);
}

BOOST_AUTO_TEST_CASE(declaredWidthValidatesAndMemoizes)
{
    ResourceInstance inst;
    Journal journal(inst);
    NoBits bits;
    GraphEvaluator graph(inst, bits, journal);

    SymId width = constantSym(journal, 3);
    SymId declared = compSym(journal, CDeclaredWidth{}, {width});
    BOOST_CHECK_EQUAL(graph.forceInt(declared), std::int32_t{3});

    SymId negative = constantSym(journal, -1);
    SymId bad = compSym(journal, CDeclaredWidth{}, {negative});
    BOOST_CHECK_THROW(graph.force(bad), EvalError);
}

BOOST_AUTO_TEST_CASE(selfReferentialStringWidthFallsBackOnce)
{
    ResourceInstance inst;
    Journal journal(inst);
    NoBits bits;
    GraphEvaluator graph(inst, bits, journal);

    SymId valueSym = journal.addSym(Sym{});
    journal.addEquation(CConstant{Value{std::string("hello")}}, {valueSym},
                        yy::location());

    // width = width + width: forcing it reports a cycle.
    SymId width = journal.addSym(Sym{});
    journal.addEquation(CBinary{BinOp::Add}, {width, width, width},
                        yy::location());

    SymId declared = compSym(journal, CDeclaredWidth{}, {width});
    NodeId node = testNode(inst,
        StringFieldData{SimpleType::String, 0, valueSym, declared});
    inst.nodes[node].size =
        compSym(journal, CStringSize{node}, {valueSym, declared});

    BOOST_CHECK_EQUAL(graph.prepareString(node), std::string("hello"));
    BOOST_CHECK(inst.syms[declared].state == SymState::Known);
    BOOST_CHECK_EQUAL(asInt(inst.syms[declared].value), -1);
    BOOST_CHECK_EQUAL(graph.sizeOf(node), 40u);

    // Repeating the query must not revisit the cyclic width.
    BOOST_CHECK_EQUAL(graph.prepareString(node), std::string("hello"));
    BOOST_CHECK_EQUAL(graph.sizeOf(node), 40u);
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

BOOST_AUTO_TEST_CASE(rollbackRestoresObjectsAndTables)
{
    ResourceInstance inst;
    Journal journal(inst);

    NodeId node = journal.addNode(Node{SequenceData{}});
    Sym symState;
    SymId sym = journal.addSym(std::move(symState));
    LabelKey key{"label", {}};

    journal.checkpoint();

    Sym changed = inst.syms[sym];
    changed.state = SymState::Known;
    changed.value = Value{std::int32_t{7}};
    journal.setSym(sym, std::move(changed));

    Node changedNode = inst.nodes[node];
    changedNode.children.count = 3;
    journal.setNode(node, std::move(changedNode));

    journal.setLabel(key, node);
    journal.setCount(key, 5);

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
