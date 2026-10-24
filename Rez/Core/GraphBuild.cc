#include "Core/GraphBuild.h"

#include "Core/Journal.h"

#include <cassert>
#include <cstdint>
#include <utility>

namespace
{

SymId bareSym(Journal& journal, yy::location loc)
{
    Sym sym;
    sym.loc = std::move(loc);
    return journal.addSym(std::move(sym));
}

// Assign end positions top-down, sharing every boundary with the following
// sibling's start, and emit one relation per node.
void placeNode(ResourceInstance& inst, Journal& journal, NodeId id, SymId endSym)
{
    Node& node = inst.nodes[id];
    node.end = endSym;

    if(nodeKind(node) == NodeKind::Sequence)
    {
        if(node.children.count == 0)
        {
            // An empty sequence has no extent: its two boundaries are the same
            // position. The copy links the incoming boundary to the outgoing
            // one, which the parent uses as the next sibling's start.
            SymId zero = addConstantSym(journal, Value{std::int32_t{0}},
                                        node.loc);
            addEquationTo(journal, node.end, CBinary{BinOp::Add},
                          {node.start, zero}, node.loc);
            addEquationTo(journal, node.size,
                          CConstant{Value{std::int32_t{0}}}, {}, node.loc);
            return;
        }

        for(std::uint32_t i = 0; i + 1 < node.children.count; ++i)
            placeNode(inst, journal, inst.child(id, i),
                      inst.nodes[inst.child(id, i + 1)].start);
        placeNode(inst, journal, inst.child(id, node.children.count - 1),
                  endSym);

        // A sequence's size is the distance between its two boundaries.
        addEquationTo(journal, node.size, CBinary{BinOp::Sub},
                      {node.end, node.start}, node.loc);
        return;
    }

    // A field's end is its start plus its size.
    addEquationTo(journal, node.end, CBinary{BinOp::Add},
                  {node.start, node.size}, node.loc);
}

} // namespace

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

void buildStructuralEquations(ResourceInstance& inst, Journal& journal)
{
    assert(inst.root.valid());
    if(!inst.root.valid())
        return;

    // RootStart is 0. The anchor goes on the root's start symbol, which is the
    // first child's start, so no node's start is overwritten.
    addEquationTo(journal, inst.nodes[inst.root].start,
                  CConstant{Value{std::int32_t{0}}}, {},
                  inst.nodes[inst.root].loc);

    // RootEnd anchors the other side in DeRez. In Rez the terminal boundary is
    // simply where the last field ends.
    SymId endSym =
        inst.rootEnd.valid()
            ? inst.rootEnd
            : bareSym(journal, inst.nodes[inst.root].loc);

    placeNode(inst, journal, inst.root, endSym);
}
