#include "Expression.h"

#include <cassert>
#include <iostream>

#include "Diagnostic.h"
#include "RezWorld.h"

IdentifierExpr::IdentifierExpr(std::string id, yy::location loc)
    : Expression(std::move(loc)), id(std::move(id))
{
}

void IdentifierExpr::addArgument(ExprPtr e)
{
    arguments.push_back(std::move(e));
}

void CompoundExpr::addItem(ExprPtr item)
{
    tokens.push_back(Token{std::move(item), Delimiter::none});
}

void CompoundExpr::addComma()
{
    tokens.push_back(Token{nullptr, Delimiter::comma});
}

void CompoundExpr::addSemicolon()
{
    tokens.push_back(Token{nullptr, Delimiter::semicolon});
}

void CompoundExpr::append(const CompoundExprPtr& other)
{
    if(other)
        tokens.insert(tokens.end(), other->tokens.begin(), other->tokens.end());
}

ExprPtr CompoundExpr::getItem(int i) const
{
    for(const Token& token : tokens)
    {
        if(!token.item)
            continue;
        if(i == 0)
            return token.item;
        --i;
    }
    return nullptr;
}

int CompoundExpr::size() const
{
    int n = 0;
    for(const Token& token : tokens)
        if(token.item)
            ++n;
    return n;
}

CaseExpr::CaseExpr(const std::string& tag, CompoundExprPtr expr, yy::location loc)
    : Expression(std::move(loc)), tag(tag), expr(std::move(expr))
{
}

PeekExpr::PeekExpr(ExprPtr addr, ExprPtr offset, ExprPtr size, yy::location loc)
    : Expression(std::move(loc)), addr(std::move(addr)),
      offset(std::move(offset)), size(std::move(size))
{
}

PeekExpr::PeekExpr(ExprPtr addr, int size, yy::location loc)
    : Expression(std::move(loc)),
      addr(std::move(addr)),
      offset(std::make_shared<IntExpr>(0, loc)),
      size(std::make_shared<IntExpr>(size, loc))
{
}

namespace
{

struct ConstantEvalFailure {};

int constantInt(const ExprPtr& expr, RezWorld& world)
{
    if(auto e = std::dynamic_pointer_cast<IntExpr>(expr))
        return e->getValue();

    if(auto e = std::dynamic_pointer_cast<BinaryExpr>(expr))
    {
        int a = constantInt(e->getLHS(), world);
        int b = constantInt(e->getRHS(), world);
        switch(e->getOp())
        {
            case BinaryOp::XOR:        return a ^ b;
            case BinaryOp::OR:         return a | b;
            case BinaryOp::AND:        return a & b;
            case BinaryOp::SHIFTLEFT:  return a << b;
            case BinaryOp::SHIFTRIGHT: return a >> b;
            case BinaryOp::EQUAL:      return a == b;
            case BinaryOp::NOTEQUAL:   return a != b;
            case BinaryOp::PLUS:       return a + b;
            case BinaryOp::MINUS:      return a - b;
            case BinaryOp::MULTIPLY:   return a * b;
            case BinaryOp::DIVIDE:
                if(b == 0)
                {
                    world.problem(Diagnostic(Diagnostic::error,
                                             "division by zero", e->location));
                    return 0;
                }
                return a / b;
            case BinaryOp::CONCAT:
                break;
        }
    }

    if(auto e = std::dynamic_pointer_cast<UnaryExpr>(expr))
    {
        int a = constantInt(e->getOperand(), world);
        switch(e->getOp())
        {
            case UnaryOp::MINUS:      return -a;
            case UnaryOp::COMPLEMENT: return ~a;
        }
    }

    world.problem(Diagnostic(Diagnostic::error,
                             "expected a constant expression", expr->location));
    throw ConstantEvalFailure{};
}

std::string constantString(const ExprPtr& expr, RezWorld& world)
{
    if(auto e = std::dynamic_pointer_cast<StringExpr>(expr))
        return e->getValue();

    if(auto e = std::dynamic_pointer_cast<BinaryExpr>(expr))
    {
        if(e->getOp() == BinaryOp::CONCAT)
            return constantString(e->getLHS(), world)
                 + constantString(e->getRHS(), world);
    }

    world.problem(Diagnostic(Diagnostic::error,
                             "expected a constant string expression", expr->location));
    throw ConstantEvalFailure{};
}

} // namespace

int evaluateConstantInt(const ExprPtr& expr, RezWorld& world, yy::location loc)
{
    try
    {
        return constantInt(expr, world);
    }
    catch(ConstantEvalFailure&)
    {
        return 0;
    }
}

std::string evaluateConstantString(const ExprPtr& expr, RezWorld& world, yy::location loc)
{
    try
    {
        return constantString(expr, world);
    }
    catch(ConstantEvalFailure&)
    {
        return "";
    }
}
