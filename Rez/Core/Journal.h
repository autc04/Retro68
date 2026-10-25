#ifndef REZ_CORE_JOURNAL_H
#define REZ_CORE_JOURNAL_H

#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <span>
#include <variant>
#include <vector>

#include "Core/Model.h"

// Undo journal for ResourceInstance mutations. A checkpoint records the top of
// the journal; rollback replays the entries in reverse. Allocation entries
// carry the container size to restore, so the arenas themselves need no
// snapshot. Mutations of existing objects record the old object.
//
// Every mutation goes through the journal, in Rez as well, even though Rez
// never takes a checkpoint. That keeps the journaled and unjournaled paths
// from diverging.
class Journal
{
public:
    explicit Journal(ResourceInstance& inst) : inst(inst) {}

    // The checkpoint stack lives in the journal; callers never hold a
    // checkpoint value.
    void checkpoint();
    void rollback();

    // Allocations are performed and recorded together.
    SymId addSym(Sym sym);
    NodeId addNode(Node node);
    ScopeId addScope(Scope scope);
    // Appends a completed child list; one allocation entry covers the run.
    IdList<NodeTag> addChildIds(std::span<const NodeId> ids);

    // Equations are created whole: the operand run, the equation, and one
    // incidence per operand. The still-unknown operands become pending
    // evaluation work.
    EquationId addEquation(EquationData data, std::initializer_list<SymId> operands,
                           yy::location loc);
    EquationId addEquation(EquationData data, std::span<const SymId> operands,
                           yy::location loc);

    // Adds an incidence that is not an operand: "the equation also depends on
    // this sym". Used for dependencies that evaluation discovers at runtime,
    // such as the layout state a CPeek reads. Re-adding an existing dependency
    // is a no-op.
    void addDependency(EquationId equation, SymId sym);

    void addArrayConstraint(ResourceInstance::ArrayConstraint constraint);

    // Equations whose result may change since the last
    // takePendingEquations(). A new equation is queued directly; setting a sym
    // queues every equation that mentions it. GraphEvaluator::apply drains the
    // list; force() asserts it is empty.
    std::vector<EquationId> takePendingEquations();
    const std::vector<EquationId>& pendingEquations() const { return pending; }

    // Single-shot changes to existing objects.
    void setSym(SymId id, Sym sym);
    void setNode(NodeId id, Node node);

    // Record an old object for callers that mutate a field directly, e.g. the
    // evaluator's state transitions.
    void recordSym(SymId id, Sym old);
    void recordNode(NodeId id, Node old);

    // Keyed tables. The entry remembers whether the key existed, so an
    // overwrite is restored correctly.
    void setLabel(const LabelKey& key, NodeId value);
    void setCount(const LabelKey& key, std::uint32_t value);

private:
    struct Allocation
    {
        enum class Kind
        {
            Syms,
            Nodes,
            Scopes,
            ChildIds,
            Operands,
            Equations,
            Incidences,
            ArrayConstraints
        };

        Kind kind;
        std::uint32_t size;
    };

    struct SymChange
    {
        SymId id;
        Sym old;
    };

    struct NodeChange
    {
        NodeId id;
        Node old;
    };

    struct LabelChange
    {
        LabelKey key;
        bool existed;
        NodeId old;
    };

    struct CountChange
    {
        LabelKey key;
        bool existed;
        std::uint32_t old;
    };

    using Entry = std::variant<Allocation, SymChange, NodeChange,
                               LabelChange, CountChange>;

    void undo(const Entry& entry);
    void enqueueIncidentEquations(SymId id);

    struct Checkpoint
    {
        std::size_t entries;
        std::size_t pending;
    };

    ResourceInstance& inst;
    std::vector<Entry> entries;
    std::vector<Checkpoint> checkpoints;
    std::vector<EquationId> pending;
};

#endif // REZ_CORE_JOURNAL_H
