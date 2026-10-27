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

// The bytes of a string field and the two facts emission needs about them.
struct PreparedString
{
    std::string text;              // emitted bytes, including NUL padding
    std::int32_t length = 0;       // logical content length; the pstring/wstring prefix
    std::int32_t truncated = 0;    // characters/bytes dropped by the width or cap
    bool missingTerminator = false; // cstring filled exactly, so no room for '\0'
};

// Graph evaluator: propagates values through the equation graph and answers
// queries about them. Evaluation is a worklist fixpoint started by apply();
// force() is a plain read once the graph is settled.
class GraphEvaluator
{
public:
    GraphEvaluator(ResourceInstance& inst, BitSource& bits, Journal& journal)
        : inst(inst), bits(bits), journal(journal)
    {}

    // Enqueue the given equations and propagate to a fixpoint. The journal's
    // pending list is the usual input.
    void apply(std::span<const EquationId> pending);

    // Query a sym in a settled graph. Unknown throws UnknownValue.
    Value force(SymId id);
    std::int32_t forceInt(SymId id);

    std::uint64_t startOf(NodeId node);
    std::uint64_t endOf(NodeId node);
    std::uint64_t sizeOf(NodeId node);

    PreparedString prepareString(NodeId nodeId);
    static unsigned stringPrefixBits(SimpleType type);

private:
    // Evaluate one equation against its current operand values and write back
    // whatever it derives. A newly known sym dirties its equations.
    void evaluateEquation(EquationId id);
    void enqueueIncidentEquations(SymId id);

    // The abstract operation on an equation. `in[i]` is operand i's value, or
    // nullptr if it is not decided; `out[i]` is parallel and receives whatever
    // the equation can derive from that state, including a value for an
    // operand that is already known. The applier compares such a value with the
    // known one and reports a contradiction, so bodies do not inspect the
    // target's state. Throws EvalError when the relation's own rules fail
    // (range, width, ...). The dispatcher overload forwards to the per-kind
    // ones.
    void tryEvaluate(const EquationData& data, std::span<const Value* const> in,
                     std::span<std::optional<Value>> out,
                     const yy::location& loc);
    void tryEvaluate(const CConstant& data, std::span<const Value* const> in,
                     std::span<std::optional<Value>> out,
                     const yy::location& loc);
    void tryEvaluate(const CRange& data, std::span<const Value* const> in,
                     std::span<std::optional<Value>> out,
                     const yy::location& loc);
    void tryEvaluate(const CBinary& data, std::span<const Value* const> in,
                     std::span<std::optional<Value>> out,
                     const yy::location& loc);
    void tryEvaluate(const CUnary& data, std::span<const Value* const> in,
                     std::span<std::optional<Value>> out,
                     const yy::location& loc);
    void tryEvaluate(const CPeek& data, std::span<const Value* const> in,
                     std::span<std::optional<Value>> out,
                     const yy::location& loc);
    void tryEvaluate(const CFillSize& data, std::span<const Value* const> in,
                     std::span<std::optional<Value>> out,
                     const yy::location& loc);
    void tryEvaluate(const CAlignSize& data, std::span<const Value* const> in,
                     std::span<std::optional<Value>> out,
                     const yy::location& loc);
    void tryEvaluate(const CStringSize& data, std::span<const Value* const> in,
                     std::span<std::optional<Value>> out,
                     const yy::location& loc);
    void tryEvaluate(const CPrefixedStringSize& data,
                     std::span<const Value* const> in,
                     std::span<std::optional<Value>> out,
                     const yy::location& loc);
    void tryEvaluate(const CScannedStringSize& data,
                     std::span<const Value* const> in,
                     std::span<std::optional<Value>> out,
                     const yy::location& loc);
    void tryEvaluate(const CDeclaredStringSize& data,
                     std::span<const Value* const> in,
                     std::span<std::optional<Value>> out,
                     const yy::location& loc);
    void tryEvaluate(const CFieldValue& data,
                     std::span<const Value* const> in,
                     std::span<std::optional<Value>> out,
                     const yy::location& loc);

    PreparedString normalizeString(SimpleType type, std::string str,
                                   int declared, yy::location loc) const;

    ResourceInstance& inst;
    BitSource& bits;
    Journal& journal;
    std::vector<EquationId> worklist;
};

#endif // REZ_CORE_GRAPHEVAL_H
