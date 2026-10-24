#ifndef REZ_CORE_GRAPHEVAL_H
#define REZ_CORE_GRAPHEVAL_H

#include <cstdint>
#include <optional>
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

// Graph evaluator: forces symbols, computes positions and sizes, prepares
// strings. Shared between Rez and DeRez.
class GraphEvaluator
{
public:
    GraphEvaluator(ResourceInstance& inst, BitSource& bits, Journal& journal)
        : inst(inst), bits(bits), journal(journal)
    {}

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
    Value evaluate(const Equation& equation);
    std::string normalizeString(const StringFieldData& data, std::string str,
                                int declared, yy::location loc) const;

    ResourceInstance& inst;
    BitSource& bits;
    Journal& journal;
    std::vector<SymId> stack;
};

#endif // REZ_CORE_GRAPHEVAL_H
