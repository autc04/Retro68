#include "Core/GraphBuild.h"

#include "Core/Journal.h"

#include <cassert>
#include <utility>

SymId addEquationSym(Journal& journal, EquationData data,
                     std::vector<SymId> operands, yy::location loc)
{
    Sym sym;
    sym.loc = loc;
    SymId out = journal.addSym(std::move(sym));

    operands.insert(operands.begin(), out);
    journal.addEquation(std::move(data), operands, std::move(loc));
    return out;
}

void addEquationTo(Journal& journal, SymId out, EquationData data,
                   std::vector<SymId> operands, yy::location loc)
{
    assert(out.valid());
    operands.insert(operands.begin(), out);
    journal.addEquation(std::move(data), operands, std::move(loc));
}

SymId addConstantSym(Journal& journal, Value value, yy::location loc)
{
    return addEquationSym(journal, CConstant{std::move(value)}, {},
                          std::move(loc));
}
