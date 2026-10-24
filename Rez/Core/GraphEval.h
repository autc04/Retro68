#ifndef REZ_CORE_GRAPHEVAL_H
#define REZ_CORE_GRAPHEVAL_H

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "Core/Model.h"

// Driver-specific bit source for CPeek equations. Rez reads from the symbolic
// layout tree; DeRez reads from the concrete resource buffer.
class BitSource
{
public:
    virtual ~BitSource() = default;
    virtual std::int32_t readBits(std::int64_t pos, std::int32_t width,
                                  const yy::location& loc) = 0;
};

class Journal;

// Graph evaluator: propagates values through the equation graph and answers
// queries about them. Evaluation is a worklist fixpoint started by apply();
// force() is a plain read once the graph is settled.
class GraphEvaluator
{
public:
    GraphEvaluator(ResourceInstance& inst, BitSource& bits, Journal& journal)
        : inst(inst), bits(bits), journal(journal)
    {}

    // Enqueue the given syms and propagate to a fixpoint. The journal's pending
    // list is the usual input.
    void apply(std::span<const SymId> pending);

    Value force(SymId id);
    std::int32_t forceInt(SymId id);

    // Solve one equation for `query`. Returns nullopt when an operand is
    // unknown or the equation cannot be solved in that direction; throws
    // EvalError on a real failure. The current equation set solves only the
    // conventional output, operands[0].
    std::optional<Value> tryEvaluate(EquationId id, SymId query);

    std::uint64_t startOf(NodeId node);
    std::uint64_t endOf(NodeId node);
    std::uint64_t sizeOf(NodeId node);

    std::string prepareString(NodeId nodeId);
    static unsigned stringPrefixBits(SimpleType type);

private:
    void enqueue(SymId id);
    void evaluateSym(SymId id);
    void enqueueOperands(const Equation& equation);
    void enqueueNeighbors(SymId id);
    [[noreturn]] void explainUnknown(SymId id);

    // Operand read used during evaluation: reports missing information as an
    // exception instead of running the diagnostic path in explainUnknown().
    Value read(SymId id) const;

    Value evaluate(const Equation& equation);
    std::string normalizeString(const StringFieldData& data, std::string str,
                                int declared, yy::location loc) const;

    ResourceInstance& inst;
    BitSource& bits;
    Journal& journal;
    std::vector<SymId> worklist;
};

#endif // REZ_CORE_GRAPHEVAL_H
