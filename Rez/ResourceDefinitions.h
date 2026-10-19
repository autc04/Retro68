#ifndef RESOURCEDEFINITIONS_H
#define RESOURCEDEFINITIONS_H

#include <iosfwd>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "Expression.h"
#include "ResType.h"

#include "location.hh"

class TypeSpec
{
    ResType type;
    int id;
public:
    static const int noID = 65536;

    TypeSpec() : id(noID) {}
    TypeSpec(ResType type) : type(type), id(noID) {}
    TypeSpec(ResType type, int id) : type(type), id(id) {}

    ResType getType() const { return type; }
    int getID() const { return id; }

    bool hasID() const { return id != noID; }

    bool operator<(TypeSpec y) const
    {
        if(type < y.type)
            return true;
        else if(y.type < type)
            return false;
        else
            return id < y.id;
    }
};

std::ostream& operator<<(std::ostream& out, TypeSpec ts);

class Field
{
public:
    yy::location location;

    virtual ~Field() = default;
};
typedef std::shared_ptr<Field> FieldPtr;

class SimpleField : public Field
{
public:
    enum class Type
    {
        boolean, byte, integer, longint, rect, point, char_,
        pstring, wstring, string, bitstring
    };

    enum class Attrs
    {
        none = 0, hex = 1, key = 2, unsigned_ = 4, literal = 8, binary = 16
    };

    Type type = Type::integer;
    Attrs attrs = Attrs::none;
    ExprPtr arrayCount;

    ExprPtr value;
    std::map<std::string, ExprPtr> namedValues;
    ExprPtr lastNamedValue;

    void addNamedValue(std::string n);
    void addNamedValue(std::string n, ExprPtr val);
};
typedef std::shared_ptr<SimpleField> SimpleFieldPtr;

class FillAlignField : public Field
{
public:
    enum class Type
    {
        bit, nibble, byte, word, long_
    };

    FillAlignField(Type type, bool isAlign, ExprPtr count = ExprPtr());

    Type getType() const { return type; }
    bool isAligned() const { return isAlign; }
    ExprPtr getCount() const { return count; }

private:
    Type type;
    ExprPtr count;
    bool isAlign;
};

inline SimpleField::Attrs operator|(SimpleField::Attrs a, SimpleField::Attrs b)
{
    return SimpleField::Attrs( int(a) | int(b) );
}

class LabelField : public Field
{
    std::string name;
public:
    LabelField(std::string name);

    const std::string& getName() const { return name; }
};
typedef std::shared_ptr<LabelField> LabelFieldPtr;

class FieldList : public Field
{
protected:
    std::vector<FieldPtr> fields;
public:
    ~FieldList() override = default;
    void addField(FieldPtr field, yy::location loc);
    void addLabel(std::string name, yy::location loc);

    const std::vector<FieldPtr>& getFields() const { return fields; }
};
typedef std::shared_ptr<FieldList> FieldListPtr;

class ArrayField : public FieldList
{
    std::string name;
    ExprPtr arrayCount;
public:
    ArrayField(std::string name /* or empty */, ExprPtr count /* may be null*/);

    const std::string& getName() const { return name; }
    ExprPtr getCount() const { return arrayCount; }
};
typedef std::shared_ptr<ArrayField> ArrayFieldPtr;

class SwitchField : public Field
{
    std::map<std::string, FieldListPtr> cases;
public:
    void addCase(const std::string name, FieldListPtr alternative);

    const std::map<std::string, FieldListPtr>& getCases() const { return cases; }
};
typedef std::shared_ptr<SwitchField> SwitchFieldPtr;

class TypeDefinition : public FieldList
{
};
typedef std::shared_ptr<TypeDefinition> TypeDefinitionPtr;

#endif // RESOURCEDEFINITIONS_H
