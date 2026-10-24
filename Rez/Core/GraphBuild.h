#ifndef REZ_CORE_GRAPHBUILD_H
#define REZ_CORE_GRAPHBUILD_H

#include <vector>

#include "Core/Model.h"

class Journal;

// Allocate a fresh sym and link an equation whose conventional output is that
// sym. The operand list does not include the output; these helpers prepend it.
SymId addEquationSym(Journal& journal, EquationData data,
                     std::vector<SymId> operands, yy::location loc);

// Link an equation to a sym that already exists, e.g. a lowering placeholder.
void addEquationTo(Journal& journal, SymId out, EquationData data,
                   std::vector<SymId> operands, yy::location loc);

// Allocate a sym known to be a constant.
SymId addConstantSym(Journal& journal, Value value, yy::location loc);

// Assign positions for a finished tree and emit its structural relations.
// Every boundary position is one symbol: a node's end is the next sibling's
// start, a sequence's start is its first child's start, and its end is its last
// child's end. Each field gets `end = start + size`; each sequence gets
// `size = end - start`. Requires inst.root to be set; the DeRez driver must
// also have set inst.rootEnd.
void buildStructuralEquations(ResourceInstance& inst, Journal& journal);

#endif // REZ_CORE_GRAPHBUILD_H
