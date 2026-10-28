#ifndef DIAGNOSTIC_H
#define DIAGNOSTIC_H

#include <string>
#include <iosfwd>
#include "location.hh"

class Diagnostic
{
public:
    enum Severity
    {
        warning,
        error,
        fatalError
    };

    Diagnostic();
    Diagnostic(Severity sev, std::string msg, yy::location loc);

    bool isError() const { return severity >= error; }

private:
    Severity severity;
    std::string message;
    yy::location location;

    friend std::ostream& operator<<(std::ostream&, const Diagnostic&);
};

std::ostream& operator<<(std::ostream&, const Diagnostic&);

// "file:line:column" for a source position. Empty for an unset location: a
// default-constructed yy::location is 1:1 and carries no filename, so the
// filename is what marks a location as real.
std::string formatLocation(const yy::location& loc);

#endif // DIAGNOSTIC_H
