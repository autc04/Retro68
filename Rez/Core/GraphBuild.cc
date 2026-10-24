#include "Core/GraphBuild.h"

#include "Core/Journal.h"

#include <cassert>
#include <cstdint>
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

void buildStructuralEquations(ResourceInstance& inst, Journal& journal)
{
    assert(inst.root.valid());
    if(!inst.root.valid())
        return;

    // RootStart is 0; in DeRez, RootEnd anchors the other side.
    addEquationTo(journal, inst.nodes[inst.root].start,
                  CConstant{Value{std::int32_t{0}}}, {},
                  inst.nodes[inst.root].loc);
    if(inst.nodes[inst.root].end.valid() && inst.rootEnd.valid())
        addEquationTo(journal, inst.nodes[inst.root].end, CEnd{},
                      {inst.rootEnd}, inst.nodes[inst.root].loc);

    inst.nodes.forEach(
        [&](NodeId id, Node& node)
        {
            if(id == inst.root || !node.parent.valid())
                return;

            const NodeId parentId = node.parent;
            const Node& parent = inst.nodes[parentId];

            std::uint32_t index = parent.children.count;
            for(std::uint32_t i = 0; i < parent.children.count; ++i)
                if(inst.child(parentId, i) == id)
                {
                    index = i;
                    break;
                }
            assert(index < parent.children.count);
            if(index >= parent.children.count)
                return;

            // start(id) = start(parent) + sum of preceding sibling sizes.
            if(node.start.valid())
            {
                std::vector<SymId> ops{parent.start};
                for(std::uint32_t i = 0; i < index; ++i)
                    ops.push_back(inst.nodes[inst.child(parentId, i)].size);
                addEquationTo(journal, node.start, CStart{}, std::move(ops),
                              node.loc);
            }

            // end(id) = end(parent) - sum of following sibling sizes.
            if(node.end.valid() && parent.end.valid())
            {
                std::vector<SymId> ops{parent.end};
                for(std::uint32_t i = index + 1; i < parent.children.count; ++i)
                    ops.push_back(inst.nodes[inst.child(parentId, i)].size);
                addEquationTo(journal, node.end, CEnd{}, std::move(ops),
                              node.loc);
            }
        });

    // A sequence's size is the sum of its children.
    inst.nodes.forEach(
        [&](NodeId id, Node& node)
        {
            if(nodeKind(node) != NodeKind::Sequence || !node.size.valid())
                return;

            std::vector<SymId> ops;
            ops.reserve(node.children.count);
            for(std::uint32_t i = 0; i < node.children.count; ++i)
                ops.push_back(inst.nodes[inst.child(id, i)].size);
            addEquationTo(journal, node.size, CSum{}, std::move(ops), node.loc);
        });
}
