#ifndef REZ_CORE_GRAPHEVAL_H
#define REZ_CORE_GRAPHEVAL_H

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "Core/Model.h"

// A value that the current state does not determine. It is the signal of the
// query surface (force, forceInt, startOf, endOf, sizeOf, prepareString), not
// of evaluation itself: Materializer and LayoutDecoder treat it as a failure.
//
// `sym` is the queried symbol when the failure has one. An equation that reads
// state outside its operand list (CPeek) records it as a dependency.
class UnknownValue : public EvalError
{
public:
    UnknownValue(std::string message, yy::location loc, SymId sym = noSym)
        : EvalError(std::move(message), std::move(loc)), sym(sym)
    {}

    SymId sym;
};

// Driver-specific bit source for CPeek equations. Rez reads from the symbolic
// layout tree; DeRez reads from the concrete resource buffer.
class BitSource
{
public:
    virtual ~BitSource() = default;

    // Throws UnknownValue when the bits cannot be read from the current state:
    // a peek into an unresolved hole, or a position that is not determined.
    // Invalid widths, negative positions, and peeks outside the resource throw
    // EvalError.
    virtual std::int32_t readBits(std::int64_t pos, std::int32_t width,
                                  const yy::location& loc) = 0;
};

class Journal;

// Size in bits of a string field with a declared width: the width, capped per
// type, plus the type's prefix. Shared by instantiation (constant widths) and
// the CDeclaredStringSize equation.
std::int32_t declaredStringBits(SimpleType type, std::int32_t declared,
                                std::uint64_t maxBits, yy::location loc);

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

    // Query a sym in a settled graph. Unknown throws UnknownValue, Failed
    // throws EvalError.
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

    // Operand read used during evaluation: nullopt while the sym is not
    // decided, EvalError when it has failed.
    std::optional<Value> read(SymId id) const;

    // nullopt when the equation cannot produce a value from the current state;
    // throws EvalError on a real failure. `equationId` is needed to record
    // dependencies that evaluation discovers (CPeek).
    std::optional<Value> evaluate(EquationId equationId);
    std::string normalizeString(SimpleType type, std::string str,
                                int declared, yy::location loc) const;

    ResourceInstance& inst;
    BitSource& bits;
    Journal& journal;
    std::vector<SymId> worklist;
};

#endif // REZ_CORE_GRAPHEVAL_H
