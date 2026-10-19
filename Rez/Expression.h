#ifndef EXPRESSION_H
#define EXPRESSION_H

#include <memory>
#include <string>
#include <vector>

#include "location.hh"

class RezWorld;

class Expression;
class CompoundExpr;
class IdentifierExpr;
class CaseExpr;
typedef std::shared_ptr<Expression> ExprPtr;
typedef std::shared_ptr<CompoundExpr> CompoundExprPtr;
typedef std::shared_ptr<IdentifierExpr> IdentifierExprPtr;
typedef std::shared_ptr<CaseExpr> CaseExprPtr;

enum class BinaryOp
{
    XOR, OR, AND, SHIFTLEFT, SHIFTRIGHT, EQUAL, NOTEQUAL, PLUS, MINUS, MULTIPLY, DIVIDE, CONCAT
};

enum class UnaryOp
{
    MINUS, COMPLEMENT
};

class Expression
{
public:
    yy::location location;

    explicit Expression(yy::location loc) : location(std::move(loc)) {}
    virtual ~Expression() = default;
};

class StringExpr : public Expression
{
    std::string str;
public:
    StringExpr(const std::string& str, yy::location loc)
        : Expression(std::move(loc)), str(str)
    {}

    const std::string& getValue() const { return str; }
};

class IntExpr : public Expression
{
    int val;
public:
    IntExpr(int val, yy::location loc) : Expression(std::move(loc)), val(val) {}

    int getValue() const { return val; }
};

class CompoundExpr : public Expression
{
public:
    enum class Delimiter
    {
        none, comma, semicolon
    };

    struct Token
    {
        ExprPtr item;                 // null for a delimiter token
        Delimiter delimiter = Delimiter::none;
    };

    explicit CompoundExpr(yy::location loc) : Expression(std::move(loc)) {}

    void addItem(ExprPtr item);
    void addComma();
    void addSemicolon();
    void append(const CompoundExprPtr& other);

    const std::vector<Token>& getTokens() const { return tokens; }

    // Item view: delimiters are skipped.
    ExprPtr getItem(int i) const;
    int size() const;

private:
    std::vector<Token> tokens;
};

class CaseExpr : public Expression
{
    std::string tag;
    CompoundExprPtr expr;
    friend class SwitchField;
public:
    CaseExpr(const std::string& tag, CompoundExprPtr expr, yy::location loc);

    const std::string& getTag() const { return tag; }
    const CompoundExprPtr& getBody() const { return expr; }
};

class BinaryExpr : public Expression
{
    BinaryOp op;
    ExprPtr a, b;
public:
    BinaryExpr(BinaryOp op, ExprPtr a, ExprPtr b, yy::location loc)
        : Expression(std::move(loc)), op(op), a(a), b(b) {}

    BinaryOp getOp() const { return op; }
    const ExprPtr& getLHS() const { return a; }
    const ExprPtr& getRHS() const { return b; }
};

class UnaryExpr : public Expression
{
    UnaryOp op;
    ExprPtr a;
public:
    UnaryExpr(UnaryOp op, ExprPtr a, yy::location loc)
        : Expression(std::move(loc)), op(op), a(a) {}

    UnaryOp getOp() const { return op; }
    const ExprPtr& getOperand() const { return a; }
};

class IdentifierExpr : public Expression
{
public:
    std::string id;
    std::vector<ExprPtr> arguments;
    IdentifierExpr(std::string id, yy::location loc);

    void addArgument(ExprPtr e);
};

class CountOfExpr : public Expression
{
    IdentifierExprPtr arg;
public:
    CountOfExpr(IdentifierExprPtr arg, yy::location loc)
        : Expression(std::move(loc)), arg(arg)
    {}

    const IdentifierExprPtr& getArgument() const { return arg; }
};

class ArrayIndexExpr : public Expression
{
    IdentifierExprPtr arg;
public:
    ArrayIndexExpr(IdentifierExprPtr arg, yy::location loc)
        : Expression(std::move(loc)), arg(arg)
    {}

    const IdentifierExprPtr& getArgument() const { return arg; }
};

class ReadExpr : public Expression
{
    ExprPtr arg;
public:
    ReadExpr(ExprPtr arg, yy::location loc)
        : Expression(std::move(loc)), arg(arg)
    {}

    const ExprPtr& getArgument() const { return arg; }
};

class UnimplementedExpr : public Expression
{
    std::string msg;
public:
    UnimplementedExpr(std::string msg, yy::location loc)
        : Expression(std::move(loc)), msg(std::move(msg))
    {}

    const std::string& getMessage() const { return msg; }
};

class PeekExpr : public Expression
{
    ExprPtr addr;
    ExprPtr offset;
    ExprPtr size;
public:
    PeekExpr(ExprPtr addr, ExprPtr offset, ExprPtr size, yy::location loc);
    PeekExpr(ExprPtr addr, int size, yy::location loc);

    const ExprPtr& getAddress() const { return addr; }
    const ExprPtr& getOffset() const { return offset; }
    const ExprPtr& getSize() const { return size; }
};

// Constant evaluation used while parsing resource specs (IDs, names and
// attributes). Non-constant expressions are reported through the world.
int evaluateConstantInt(const ExprPtr& expr, RezWorld& world, yy::location loc);
std::string evaluateConstantString(const ExprPtr& expr, RezWorld& world, yy::location loc);

#endif // EXPRESSION_H
