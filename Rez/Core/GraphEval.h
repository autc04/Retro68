#ifndef REZ_CORE_GRAPHEVAL_H
#define REZ_CORE_GRAPHEVAL_H

#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "Core/Model.h"

// Driver-specific bit source for CPeek computations. Rez reads from the
// symbolic layout tree; DeRez reads from the concrete resource buffer.
class BitSource
{
public:
    virtual ~BitSource() = default;
    virtual std::int32_t readBits(std::int64_t pos, std::int32_t width,
                                  const yy::location& loc) = 0;
};

// Graph evaluator: forces symbols, computes positions and sizes, prepares
// strings. Shared between Rez and DeRez.
class GraphEvaluator
{
public:
    GraphEvaluator(ResourceInstance& inst, BitSource& bits)
        : inst(inst), bits(bits)
    {}

    Value force(SymId id);
    std::int32_t forceInt(SymId id);

    std::uint64_t startOf(NodeId node);
    std::uint64_t endOf(NodeId node);
    std::uint64_t sizeOf(NodeId node);

    std::string prepareString(NodeId nodeId);
    static unsigned stringPrefixBits(SimpleType type);

private:
    Value compute(SymId id);
    std::uint64_t computeStart(NodeId node);
    std::uint64_t computeEnd(NodeId node);
    std::uint64_t computeStartFromEnd(NodeId node);
    std::uint64_t computePosition(NodeId node);

    ResourceInstance& inst;
    BitSource& bits;
    std::vector<SymId> stack;
    std::map<NodeId, bool> stringFallback;
    std::map<NodeId, std::string> stringCache;
};

#endif // REZ_CORE_GRAPHEVAL_H
