#define BOOST_TEST_MODULE EvalTests
#define BOOST_TEST_DYN_LINK
#define BOOST_TEST_MAIN
#include <boost/test/unit_test.hpp>

#include <functional>
#include <string>
#include <utility>

#include "Core/Eval.h"
#include "Core/Force.h"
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

ExprId binary(Program& program, BinOp op, ExprId a, ExprId b)
{
    Expr e;
    e.kind = ExprKind::Binary;
    e.binOp = op;
    e.args = {a, b};
    return addExpr(program, std::move(e));
}

using BindingLookup = std::function<std::optional<std::int32_t>(
    const std::string&, const std::vector<std::int32_t>&)>;

class TestServices : public EvalServices
{
public:
    BindingLookup labelFn;
    BindingLookup countFn;
    std::function<std::int32_t(std::int64_t, std::int32_t,
                               const yy::location&)> peekFn;

    std::optional<std::int32_t> label(
        const std::string& name,
        const std::vector<std::int32_t>& path) override
    {
        return labelFn ? labelFn(name, path) : std::nullopt;
    }

    std::optional<std::int32_t> count(
        const std::string& name,
        const std::vector<std::int32_t>& path) override
    {
        return countFn ? countFn(name, path) : std::nullopt;
    }

    std::int32_t peek(std::int64_t position, std::int32_t width,
                      const yy::location& loc) override
    {
        if(peekFn)
            return peekFn(position, width, loc);
        return EvalServices::peek(position, width, loc);
    }
};

struct StubBitSource : BitSource
{
    std::int32_t readBits(std::int64_t, std::int32_t,
                          const yy::location& loc) override
    {
        throw EvalError("no bits in this test", loc);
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

BOOST_AUTO_TEST_CASE(namedValues)
{
    RezWorld world;
    parse(world, "type 'EVAL' { integer zero, one, two; };");

    Program& program = world.getProgram();
    const TypeDefinition& type = typeDefinition(world, "EVAL");

    Scope scope;
    scope.field = program.fieldAt(type.fields, 0);

    EvalServices services;
    ExprEvaluator evaluator(program, services);

    ExprId two = identifier(program, "two");
    BOOST_CHECK_EQUAL(asInt(evaluator.eval(two, scope)), 2);
}

BOOST_AUTO_TEST_CASE(labelProvider)
{
    RezWorld world;
    parse(world, "type 'EVAL' { integer; };");

    Program& program = world.getProgram();
    const TypeDefinition& type = typeDefinition(world, "EVAL");

    Scope scope;
    scope.field = program.fieldAt(type.fields, 0);

    TestServices services;
    services.labelFn = [](const std::string& name,
                          const std::vector<std::int32_t>& path)
        -> std::optional<std::int32_t>
    {
        if(name == "Here" && path.empty())
            return 100;
        return std::nullopt;
    };

    ExprEvaluator evaluator(program, services);

    ExprId sum = binary(program, BinOp::Add, identifier(program, "Here"),
                        intLit(program, 5));
    BOOST_CHECK_EQUAL(asInt(evaluator.eval(sum, scope)), 105);

    ExprId missing = identifier(program, "Missing");
    BOOST_CHECK_THROW(evaluator.eval(missing, scope), UnknownValue);
}

BOOST_AUTO_TEST_CASE(peekProvider)
{
    RezWorld world;
    parse(world, "type 'EVAL' { integer; };");

    Program& program = world.getProgram();
    const TypeDefinition& type = typeDefinition(world, "EVAL");

    Scope scope;
    scope.field = program.fieldAt(type.fields, 0);

    TestServices services;
    services.peekFn = [](std::int64_t position, std::int32_t width,
                         const yy::location&) -> std::int32_t
    {
        BOOST_CHECK_EQUAL(position, 13);
        BOOST_CHECK_EQUAL(width, 8);
        return 0x7F;
    };

    ExprEvaluator evaluator(program, services);

    Expr e;
    e.kind = ExprKind::Peek;
    e.args = {intLit(program, 10), intLit(program, 3), intLit(program, 8)};
    ExprId peek = addExpr(program, std::move(e));

    BOOST_CHECK_EQUAL(asInt(evaluator.eval(peek, scope)), 0x7F);
}

BOOST_AUTO_TEST_CASE(countsAndArrayIndex)
{
    RezWorld world;
    parse(world, "type 'EVAL' { integer; };");

    Program& program = world.getProgram();
    const TypeDefinition& type = typeDefinition(world, "EVAL");

    Scope scope;
    scope.field = program.fieldAt(type.fields, 0);
    scope.indices["Items"] = 2;

    TestServices services;
    services.countFn = [](const std::string& name,
                          const std::vector<std::int32_t>&)
        -> std::optional<std::int32_t>
    {
        return name == "Items" ? std::optional<std::int32_t>{3} : std::nullopt;
    };

    ExprEvaluator evaluator(program, services);

    Expr count;
    count.kind = ExprKind::CountOf;
    count.text = "Items";
    BOOST_CHECK_EQUAL(asInt(evaluator.eval(addExpr(program, count), scope)), 3);

    Expr index;
    index.kind = ExprKind::ArrayIndex;
    index.text = "Items";
    BOOST_CHECK_EQUAL(asInt(evaluator.eval(addExpr(program, index), scope)), 2);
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
    inst.program = &program;

    Scope scope;
    scope.field = program.fieldAt(type.fields, 0);
    ScopeId scopeId = inst.scopes.add(scope);

    // `two` is a named value; the result must be an explicit CBinary over two
    // constant symbols, not an opaque expression node.
    Expr sum;
    sum.kind = ExprKind::Binary;
    sum.binOp = BinOp::Add;
    sum.args = {identifier(program, "two"), intLit(program, 40)};
    ExprId sumId = addExpr(program, std::move(sum));

    Sym sym;
    sym.comp = CConstant{Value{0}};
    SymId target = inst.syms.add(sym);

    lowerExpressions(inst, {PendingExpr{target, sumId, scopeId}});

    const auto *bin = std::get_if<CBinary>(&inst.syms[target].comp);
    BOOST_REQUIRE(bin);
    BOOST_CHECK(bin->op == BinOp::Add);

    EvalServices services;
    StubBitSource bits;
    GraphEvaluator graph(inst, bits, services);
    BOOST_CHECK_EQUAL(asInt(graph.force(bin->a)), 2);
    BOOST_CHECK_EQUAL(asInt(graph.force(bin->b)), 40);
    BOOST_CHECK_EQUAL(graph.forceInt(target), 42);

    // An unknown label is a lowering error, not a deferred unknown.
    Sym placeholder;
    placeholder.comp = CConstant{Value{0}};
    SymId missing = inst.syms.add(placeholder);
    BOOST_CHECK_THROW(
        lowerExpressions(inst,
                         {PendingExpr{missing, identifier(program, "Missing"),
                                      scopeId}}),
        EvalError);
}

BOOST_AUTO_TEST_CASE(literalAndWidths)
{
    RezWorld world;
    parse(world, "type 'WIDT' { bitstring[4]; boolean; };");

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

    auto bitsWidth = fieldWidth(program, bits);
    auto flagWidth = fieldWidth(program, flag);
    auto longWidth = staticWidth(SimpleType::LongInt);

    BOOST_REQUIRE(bitsWidth);
    BOOST_REQUIRE(flagWidth);
    BOOST_REQUIRE(longWidth);
    BOOST_CHECK_EQUAL(*bitsWidth, 4u);
    BOOST_CHECK_EQUAL(*flagWidth, 1u);
    BOOST_CHECK_EQUAL(*longWidth, 32u);
}

BOOST_AUTO_TEST_SUITE_END()
