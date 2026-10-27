#define BOOST_TEST_MODULE ExprTests
#define BOOST_TEST_DYN_LINK
#define BOOST_TEST_MAIN
#include <boost/test/unit_test.hpp>

#include <limits>
#include <string>
#include <utility>

#include "Core/Expr.h"
#include "Core/GraphEval.h"
#include "Core/Journal.h"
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

ExprId addExpr(Program& program, Expr e)
{
    return program.exprs.add(std::move(e));
}

const Equation& equationOf(const ResourceInstance& inst, SymId sym)
{
    IncidenceId incidence = inst.syms[sym].incidences;
    BOOST_REQUIRE(incidence.valid());
    return inst.equations[inst.incidences[incidence].equation];
}

ExprId intLit(Program& program, std::int32_t value)
{
    Expr e;
    e.kind = ExprKind::IntLit;
    e.intValue = value;
    return addExpr(program, std::move(e));
}

ExprId identifier(Program& program, std::string name)
{
    Expr e;
    e.kind = ExprKind::Identifier;
    e.text = std::move(name);
    return addExpr(program, std::move(e));
}

struct StubBitSource : BitSource
{
    // Propagation evaluates every equation eagerly, so the peek is evaluated
    // even though this test only inspects its lowering.
    std::int32_t readBits(std::int64_t, std::int32_t,
                          const yy::location&) override
    {
        return 0;
    }
};

} // namespace

BOOST_AUTO_TEST_SUITE(EvalSuite)

BOOST_AUTO_TEST_CASE(arithmeticAndConcat)
{
    yy::location loc;

    BOOST_CHECK_EQUAL(asInt(applyBinary(BinOp::Add, Value{40}, Value{2}, loc)),
                      42);
    BOOST_CHECK_EQUAL(asInt(applyUnary(UnOp::Neg, Value{5}, loc)), -5);

    Value joined = applyBinary(BinOp::Concat, Value{std::string("a")},
                               Value{std::string("b")}, loc);
    BOOST_CHECK_EQUAL(asString(joined), "ab");

    BOOST_CHECK_THROW(applyBinary(BinOp::Div, Value{1}, Value{0}, loc),
                      EvalError);
}

BOOST_AUTO_TEST_CASE(signedArithmetic)
{
    yy::location loc;
    auto bin = [&loc](BinOp op, std::int32_t a, std::int32_t b) {
        return asInt(applyBinary(op, Value{a}, Value{b}, loc));
    };

    // Division and remainder truncate toward zero.
    BOOST_CHECK_EQUAL(bin(BinOp::Div, -7, 2), -3);
    BOOST_CHECK_EQUAL(bin(BinOp::Mod, -7, 2), -1);
    BOOST_CHECK_EQUAL(bin(BinOp::Div, 7, -2), -3);
    BOOST_CHECK_EQUAL(bin(BinOp::Mod, 7, -2), 1);
    BOOST_CHECK_EQUAL(bin(BinOp::Div, -1, 2), 0);
    BOOST_CHECK_EQUAL(bin(BinOp::Mod, -1, 2), -1);
    BOOST_CHECK_THROW(bin(BinOp::Mod, 1, 0), EvalError);

    // Apple Rez wraps the one overflowing signed quotient to INT_MIN and
    // reports a zero remainder; neither may be computed directly.
    constexpr auto intMin = std::numeric_limits<std::int32_t>::min();
    BOOST_CHECK_EQUAL(bin(BinOp::Div, intMin, -1), intMin);
    BOOST_CHECK_EQUAL(bin(BinOp::Mod, intMin, -1), 0);

    // Comparisons are signed and produce 0/1.
    BOOST_CHECK_EQUAL(bin(BinOp::Eq, -1, -1), 1);
    BOOST_CHECK_EQUAL(bin(BinOp::Gt, -1, 0), 0);
    BOOST_CHECK_EQUAL(bin(BinOp::Lt, -1, 0), 1);

    // `>>` is arithmetic; counts >= 32 saturate to the sign.
    BOOST_CHECK_EQUAL(bin(BinOp::Shr, -1, 1), -1);
    BOOST_CHECK_EQUAL(bin(BinOp::Shr, -8, 2), -2);
    BOOST_CHECK_EQUAL(bin(BinOp::Shr, -1, 32), -1);
    BOOST_CHECK_EQUAL(bin(BinOp::Shr, 1, 32), 0);

    // `<<` shifts in zeroes; out-of-range counts yield 0.
    BOOST_CHECK_EQUAL(bin(BinOp::Shl, 1, 31),
                      std::numeric_limits<std::int32_t>::min());
    BOOST_CHECK_EQUAL(bin(BinOp::Shl, 1, 32), 0);
    BOOST_CHECK_EQUAL(bin(BinOp::Shl, 1, -1), 0);

    // Arithmetic wraps modulo 2^32.
    BOOST_CHECK_EQUAL(bin(BinOp::Add,
                          std::numeric_limits<std::int32_t>::max(), 1),
                      std::numeric_limits<std::int32_t>::min());
    BOOST_CHECK_EQUAL(bin(BinOp::Mul, 0x10000, 0x10000), 0);
    BOOST_CHECK_EQUAL(bin(BinOp::Mul, -1, 2), -2);

    BOOST_CHECK_EQUAL(
        asInt(applyUnary(UnOp::Neg,
                         Value{std::numeric_limits<std::int32_t>::min()}, loc)),
        std::numeric_limits<std::int32_t>::min());
    BOOST_CHECK_EQUAL(asInt(applyUnary(UnOp::Complement, Value{0}, loc)), -1);
}

BOOST_AUTO_TEST_CASE(loweringCountOf)
{
    RezWorld world;
    parse(world, "type 'CNTL' { integer; };");

    Program& program = world.getProgram();
    const TypeDefinition& type = typeDefinition(world, "CNTL");

    ResourceInstance inst;
    Journal journal(inst);
    inst.program = &program;

    Scope scope;
    scope.field = program.fieldAt(type.fields, 0);
    scope.indices["Items"] = 2;

    // The count is a symbol and may still be unknown, so lowering copies it the
    // way a label reference does.
    SymId countSym = journal.addSym(Sym{});
    inst.counts[{"Items", {}}] = countSym;

    Expr count;
    count.kind = ExprKind::CountOf;
    count.text = "Items";
    SymId sym = lowerExpr(inst, journal, addExpr(program, std::move(count)),
                          scope);

    const Equation& equation = equationOf(inst, sym);
    const auto *copy = std::get_if<CBinary>(&equation.data);
    BOOST_REQUIRE(copy);
    BOOST_CHECK(copy->op == BinOp::Add);
    BOOST_REQUIRE_EQUAL(equation.operands.count, 3u);
    BOOST_CHECK(inst.operands[equation.operands[1]] == countSym);

    // The reference follows the count once the array decides it.
    StubBitSource bits;
    GraphEvaluator graph(inst, bits, journal);
    journal.addEquation(CConstant{Value{std::int32_t{3}}}, {countSym},
                        yy::location());
    graph.apply(journal.takePendingEquations());
    BOOST_CHECK_EQUAL(graph.forceInt(sym), 3);

    // An array index comes from the scope.
    Expr index;
    index.kind = ExprKind::ArrayIndex;
    index.text = "Items";
    sym = lowerExpr(inst, journal, addExpr(program, std::move(index)), scope);

    const auto *constant = std::get_if<CConstant>(&equationOf(inst, sym).data);
    BOOST_REQUIRE(constant);
    BOOST_CHECK_EQUAL(asInt(constant->value), 2);
}

BOOST_AUTO_TEST_CASE(loweringPeek)
{
    RezWorld world;
    parse(world, "type 'PEEK' { integer; };");

    Program& program = world.getProgram();
    const TypeDefinition& type = typeDefinition(world, "PEEK");

    ResourceInstance inst;
    Journal journal(inst);
    inst.program = &program;

    Scope scope;
    scope.field = program.fieldAt(type.fields, 0);

    Expr e;
    e.kind = ExprKind::Peek;
    e.args = {intLit(program, 10), intLit(program, 3), intLit(program, 8)};
    SymId sym = lowerExpr(inst, journal, addExpr(program, std::move(e)), scope);

    const Equation& equation = equationOf(inst, sym);
    BOOST_REQUIRE(std::get_if<CPeek>(&equation.data));
    BOOST_REQUIRE_EQUAL(equation.operands.count, 4u);

    SymId address = inst.operands[equation.operands[1]];
    SymId offset = inst.operands[equation.operands[2]];
    SymId width = inst.operands[equation.operands[3]];

    StubBitSource bits;
    GraphEvaluator graph(inst, bits, journal);
    graph.apply(journal.takePendingEquations());
    BOOST_CHECK_EQUAL(graph.forceInt(address), 10);
    BOOST_CHECK_EQUAL(graph.forceInt(offset), 3);
    BOOST_CHECK_EQUAL(graph.forceInt(width), 8);
}

BOOST_AUTO_TEST_CASE(constExpr)
{
    RezWorld world;
    parse(world, "type 'CSTX' { integer zero, one, two; };");

    Program& program = world.getProgram();
    const TypeDefinition& type = typeDefinition(world, "CSTX");

    Scope scope;
    scope.field = program.fieldAt(type.fields, 0);
    scope.indices["Items"] = 2;

    Expr sum;
    sum.kind = ExprKind::Binary;
    sum.binOp = BinOp::Add;
    sum.args = {identifier(program, "two"), intLit(program, 40)};
    BOOST_CHECK_EQUAL(
        asInt(evalConstExpr(program, addExpr(program, std::move(sum)), scope)),
        42);

    Expr index;
    index.kind = ExprKind::ArrayIndex;
    index.text = "Items";
    BOOST_CHECK_EQUAL(
        asInt(evalConstExpr(program, addExpr(program, std::move(index)),
                            scope)),
        2);

    // A label needs a layout, so it is not a constant expression.
    ExprId missing = identifier(program, "Missing");
    BOOST_CHECK_THROW(evalConstExpr(program, missing, scope), EvalError);
}

BOOST_AUTO_TEST_CASE(loweringArithmetic)
{
    RezWorld world;
    parse(world, "type 'LOWR' { integer zero, one, two; };");

    Program& program = world.getProgram();
    const TypeDefinition& type = typeDefinition(world, "LOWR");

    ResourceInstance inst;
    Journal journal(inst);
    inst.program = &program;

    Scope scope;
    scope.field = program.fieldAt(type.fields, 0);
    ScopeId scopeId = inst.scopes.add(scope);

    // `two` is a named value; the result must be an explicit CBinary equation
    // over two constant symbols, not an opaque expression node.
    Expr sum;
    sum.kind = ExprKind::Binary;
    sum.binOp = BinOp::Add;
    sum.args = {identifier(program, "two"), intLit(program, 40)};
    ExprId sumId = addExpr(program, std::move(sum));

    SymId target = journal.addSym(Sym{});

    lowerExpressions(inst, journal, {PendingExpr{target, sumId, scopeId}});

    const Equation& equation = equationOf(inst, target);
    const auto *bin = std::get_if<CBinary>(&equation.data);
    BOOST_REQUIRE(bin);
    BOOST_CHECK(bin->op == BinOp::Add);
    BOOST_REQUIRE_EQUAL(equation.operands.count, 3u);
    SymId a = inst.operands[equation.operands[1]];
    SymId b = inst.operands[equation.operands[2]];

    StubBitSource bits;
    GraphEvaluator graph(inst, bits, journal);
    graph.apply(journal.takePendingEquations());
    BOOST_CHECK_EQUAL(asInt(graph.force(a)), 2);
    BOOST_CHECK_EQUAL(asInt(graph.force(b)), 40);
    BOOST_CHECK_EQUAL(graph.forceInt(target), 42);

    // An unknown label is a lowering error, not a deferred unknown.
    SymId missing = journal.addSym(Sym{});
    BOOST_CHECK_THROW(
        lowerExpressions(inst, journal,
                         {PendingExpr{missing, identifier(program, "Missing"),
                                      scopeId}}),
        EvalError);
}

BOOST_AUTO_TEST_CASE(literalAndWidths)
{
    RezWorld world;
    parse(world, "type 'WIDT' { bitstring[4]; boolean; bitstring[33]; bitstring[0]; };");

    Program& program = world.getProgram();
    const TypeDefinition& type = typeDefinition(world, "WIDT");

    Expr neg;
    neg.kind = ExprKind::Unary;
    neg.unOp = UnOp::Neg;
    neg.args = {intLit(program, 3)};

    auto folded = literalInt(program, addExpr(program, std::move(neg)));
    BOOST_REQUIRE(folded);
    BOOST_CHECK_EQUAL(*folded, -3);

    const SimpleField& bits =
        std::get<SimpleField>(program.field(program.fieldAt(type.fields, 0)));
    const SimpleField& flag =
        std::get<SimpleField>(program.field(program.fieldAt(type.fields, 1)));
    const SimpleField& tooWide =
        std::get<SimpleField>(program.field(program.fieldAt(type.fields, 2)));
    const SimpleField& zeroWidth =
        std::get<SimpleField>(program.field(program.fieldAt(type.fields, 3)));

    auto bitsWidth = fieldWidth(program, bits);
    auto flagWidth = fieldWidth(program, flag);
    auto longWidth = staticWidth(SimpleType::LongInt);

    BOOST_REQUIRE(bitsWidth);
    BOOST_REQUIRE(flagWidth);
    BOOST_REQUIRE(longWidth);
    BOOST_CHECK_EQUAL(*bitsWidth, 4u);
    BOOST_CHECK_EQUAL(*flagWidth, 1u);
    BOOST_CHECK_EQUAL(*longWidth, 32u);

    // Apple limits bitstrings to 1..32 bits.
    BOOST_CHECK(!fieldWidth(program, tooWide));
    BOOST_CHECK(!fieldWidth(program, zeroWidth));
}

BOOST_AUTO_TEST_SUITE_END()
