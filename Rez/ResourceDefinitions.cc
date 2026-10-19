#include "ResourceDefinitions.h"

#include <ostream>

std::ostream &operator<<(std::ostream &out, TypeSpec ts)
{
    out << ts.getType();
    if(ts.hasID())
        out << " (" << ts.getID() << ")";
    return out;
}

void FieldList::addField(FieldPtr field, yy::location loc)
{
    field->location = loc;
    fields.push_back(std::move(field));
}

void FieldList::addLabel(std::string name, yy::location loc)
{
    addField(std::make_shared<LabelField>(std::move(name)), loc);
}

void SimpleField::addNamedValue(std::string n)
{
    if(lastNamedValue)
        addNamedValue(n, std::make_shared<BinaryExpr>(
            BinaryOp::PLUS, lastNamedValue,
            std::make_shared<IntExpr>(1, yy::location()), yy::location()));
    else
        addNamedValue(n, std::make_shared<IntExpr>(0, yy::location()));
}

void SimpleField::addNamedValue(std::string n, ExprPtr val)
{
    namedValues[n] = val;
    lastNamedValue = val;
}

LabelField::LabelField(std::string name)
    : name(std::move(name))
{
}

ArrayField::ArrayField(std::string name, ExprPtr count)
    : name(std::move(name)), arrayCount(std::move(count))
{
}

void SwitchField::addCase(const std::string name, FieldListPtr alternative)
{
    cases[name] = std::move(alternative);
}

FillAlignField::FillAlignField(FillAlignField::Type type, bool isAlign, ExprPtr count)
    : type(type), count(std::move(count)), isAlign(isAlign)
{
}
