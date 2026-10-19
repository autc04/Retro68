#ifndef REZ_TYPESPEC_H
#define REZ_TYPESPEC_H

#include <iosfwd>
#include <ostream>

#include "ResType.h"

// A type definition lookup key: a resource type, optionally with a resource ID
// used for ID-specific templates.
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

inline std::ostream& operator<<(std::ostream& out, TypeSpec ts)
{
    out << ts.getType();
    if(ts.hasID())
        out << " (" << ts.getID() << ")";
    return out;
}

#endif // REZ_TYPESPEC_H
