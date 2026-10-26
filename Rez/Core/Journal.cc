#include "Core/Journal.h"

#include <stdexcept>
#include <type_traits>
#include <utility>

void Journal::checkpoint()
{
    checkpoints.push_back(Checkpoint{entries.size(), pending.size()});
}

void Journal::rollback()
{
    if(checkpoints.empty())
        throw std::logic_error("journal rollback without a checkpoint");

    Checkpoint target = checkpoints.back();
    checkpoints.pop_back();
    while(entries.size() > target.entries)
    {
        undo(entries.back());
        entries.pop_back();
    }

    // GraphEvaluator::apply consumes the list through takePendingEquations(),
    // so a checkpoint is only meaningful when the graph was settled first.
    // Never grow the list back: the missing entries are gone, and re-adding
    // holes would enqueue invalid equation ids.
    if(pending.size() > target.pending)
        pending.resize(target.pending);
}

SymId Journal::addSym(Sym sym)
{
    entries.push_back(Allocation{Allocation::Kind::Syms, inst.syms.size()});
    return inst.syms.add(std::move(sym));
}

NodeId Journal::addNode(Node node)
{
    entries.push_back(Allocation{Allocation::Kind::Nodes, inst.nodes.size()});
    return inst.nodes.add(std::move(node));
}

ScopeId Journal::addScope(Scope scope)
{
    entries.push_back(Allocation{Allocation::Kind::Scopes, inst.scopes.size()});
    return inst.scopes.add(std::move(scope));
}

IdList<NodeTag> Journal::addChildIds(std::span<const NodeId> ids)
{
    entries.push_back(Allocation{Allocation::Kind::ChildIds,
                                 inst.childIds.size()});
    return inst.childIds.addRange(ids);
}

EquationId Journal::addEquation(EquationData data,
                                std::initializer_list<SymId> operands,
                                yy::location loc)
{
    return addEquation(std::move(data),
                       std::span<const SymId>(operands.begin(),
                                              operands.size()),
                       std::move(loc));
}

EquationId Journal::addEquation(EquationData data, std::span<const SymId> operands,
                                yy::location loc)
{
    entries.push_back(Allocation{Allocation::Kind::Operands,
                                 inst.operands.size()});
    IdList<SymTag> range = inst.operands.addRange(operands);

    entries.push_back(Allocation{Allocation::Kind::Equations,
                                 inst.equations.size()});
    EquationId id = inst.equations.add(
        Equation{range, std::move(data), std::move(loc)});

    for(std::uint32_t i = 0; i < range.count; ++i)
    {
        SymId sym = inst.operands[range[i]];
        entries.push_back(SymChange{sym, inst.syms[sym]});
        entries.push_back(Allocation{Allocation::Kind::Incidences,
                                     inst.incidences.size()});
        IncidenceId incidence = inst.incidences.add(
            Incidence{id, inst.syms[sym].incidences});
        inst.syms[sym].incidences = incidence;
    }

    // The new equation is the work item, regardless of whether its operands are
    // known: evaluating it with known operands verifies it.
    pending.push_back(id);
    return id;
}

void Journal::addDependency(EquationId equation, SymId sym)
{
    for(IncidenceId incidence = inst.syms[sym].incidences; incidence.valid();
        incidence = inst.incidences[incidence].next)
        if(inst.incidences[incidence].equation == equation)
            return;

    entries.push_back(SymChange{sym, inst.syms[sym]});
    entries.push_back(Allocation{Allocation::Kind::Incidences,
                                 inst.incidences.size()});
    IncidenceId incidence = inst.incidences.add(
        Incidence{equation, inst.syms[sym].incidences});
    inst.syms[sym].incidences = incidence;
}

void Journal::enqueueIncidentEquations(SymId id)
{
    for(IncidenceId incidence = inst.syms[id].incidences; incidence.valid();
        incidence = inst.incidences[incidence].next)
        pending.push_back(inst.incidences[incidence].equation);
}

std::vector<EquationId> Journal::takePendingEquations()
{
    std::vector<EquationId> equations = std::move(pending);
    pending.clear();
    return equations;
}

void Journal::addArrayConstraint(ResourceInstance::ArrayConstraint constraint)
{
    entries.push_back(
        Allocation{Allocation::Kind::ArrayConstraints,
                   static_cast<std::uint32_t>(inst.arrayConstraints.size())});
    inst.arrayConstraints.push_back(std::move(constraint));
}

void Journal::setSym(SymId id, Sym sym)
{
    entries.push_back(SymChange{id, inst.syms[id]});
    inst.syms[id] = std::move(sym);

    // A transition is not work by itself; it dirties every equation that
    // mentions the sym.
    enqueueIncidentEquations(id);
}

void Journal::setNode(NodeId id, Node node)
{
    entries.push_back(NodeChange{id, inst.nodes[id]});
    inst.nodes[id] = std::move(node);
}

void Journal::recordSym(SymId id, Sym old)
{
    entries.push_back(SymChange{id, std::move(old)});
}

void Journal::recordNode(NodeId id, Node old)
{
    entries.push_back(NodeChange{id, std::move(old)});
}

void Journal::setLabel(const LabelKey& key, NodeId value)
{
    auto it = inst.labels.find(key);
    bool existed = it != inst.labels.end();
    entries.push_back(LabelChange{key, existed, existed ? it->second : noNode});
    inst.labels[key] = value;
}

void Journal::setCount(const LabelKey& key, std::uint32_t value)
{
    auto it = inst.counts.find(key);
    bool existed = it != inst.counts.end();
    entries.push_back(CountChange{key, existed, existed ? it->second : 0});
    inst.counts[key] = value;
}

void Journal::undo(const Entry& entry)
{
    std::visit(
        [&](const auto& e)
        {
            using T = std::decay_t<decltype(e)>;
            if constexpr(std::is_same_v<T, Allocation>)
            {
                switch(e.kind)
                {
                    case Allocation::Kind::Syms:
                        inst.syms.truncate(e.size);
                        break;
                    case Allocation::Kind::Nodes:
                        inst.nodes.truncate(e.size);
                        break;
                    case Allocation::Kind::Scopes:
                        inst.scopes.truncate(e.size);
                        break;
                    case Allocation::Kind::ChildIds:
                        inst.childIds.truncate(e.size);
                        break;
                    case Allocation::Kind::Operands:
                        inst.operands.truncate(e.size);
                        break;
                    case Allocation::Kind::Equations:
                        inst.equations.truncate(e.size);
                        break;
                    case Allocation::Kind::Incidences:
                        inst.incidences.truncate(e.size);
                        break;
                    case Allocation::Kind::ArrayConstraints:
                        inst.arrayConstraints.resize(e.size);
                        break;
                }
            }
            else if constexpr(std::is_same_v<T, SymChange>)
                inst.syms[e.id] = e.old;
            else if constexpr(std::is_same_v<T, NodeChange>)
                inst.nodes[e.id] = e.old;
            else if constexpr(std::is_same_v<T, LabelChange>)
            {
                if(e.existed)
                    inst.labels[e.key] = e.old;
                else
                    inst.labels.erase(e.key);
            }
            else if constexpr(std::is_same_v<T, CountChange>)
            {
                if(e.existed)
                    inst.counts[e.key] = e.old;
                else
                    inst.counts.erase(e.key);
            }
        },
        entry);
}
