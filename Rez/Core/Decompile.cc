#include "Core/Decompile.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <limits>
#include <map>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "Core/Bits.h"
#include "Core/Compile.h"
#include "Core/Expr.h"
#include "Core/GraphEval.h"
#include "Core/Journal.h"
#include "Core/LayoutBuilder.h"
#include "Diagnostic.h"

namespace
{

// ---------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------

const IntFieldData& intData(const Node& node)
{
    if(const auto *data = std::get_if<IntFieldData>(&node.payload))
        return *data;
    throw EvalError("expected an integer field node", node.loc);
}

// BlobBitSource: CPeek over the resource bytes
// ---------------------------------------------------------------------------

class BlobBitSource : public BitSource
{
public:
    explicit BlobBitSource(BitReader& reader) : reader(reader) {}

    std::int32_t readBits(std::int64_t position, std::int32_t width,
                          const yy::location& loc) override
    {
        std::uint64_t value = 0;
        if(position < 0 || width <= 0 || width > 64
           || !reader.peekBits(static_cast<std::size_t>(position),
                               static_cast<unsigned>(width), value))
            throw EvalError("peek outside the resource", loc);
        return static_cast<std::int32_t>(value);
    }

private:
    BitReader& reader;
};

// ---------------------------------------------------------------------------
// LayoutDecoder: layout + syms + blob -> data tree
// ---------------------------------------------------------------------------

class LayoutDecoder
{
public:
    LayoutDecoder(Program& program, ResourceInstance& inst,
                  GraphEvaluator& graph, std::string_view data,
                  BitReader& reader)
        : program(program), inst(inst), graph(graph), data_(data),
          reader_(reader)
    {}

    bool decode(const TypeDefinition& type, DataCompound& compound)
    {
        return decodeFields(type.fields, inst.root, compound);
    }

    const std::string& error() const { return error_; }

private:
    bool fail(std::string message, yy::location loc);
    std::uint64_t readBitsAt(std::uint64_t position, unsigned width,
                             yy::location loc);
    std::string matchNamedValue(const SimpleField& field, const Scope& scope,
                                std::uint64_t value, unsigned width) const;
    ExprId addInt(std::int32_t value, yy::location loc);
    ExprId addString(std::string value, yy::location loc);
    ExprId addIdentifier(std::string name, yy::location loc);
    void addValueItem(DataCompound& compound, ExprId expr, yy::location loc);
    void addCompoundItem(DataCompound& compound, DataId data,
                         yy::location loc);
    bool decodeFields(IdList<FieldTag> fields, NodeId parent,
                      DataCompound& compound);
    bool decodeSimple(const SimpleField& field, NodeId node,
                      const Scope& scope, DataCompound& compound);
    bool decodeCompound(const SimpleField& field, NodeId node,
                        DataCompound& compound);
    bool decodeSwitch(const SwitchField& field, NodeId node,
                      DataCompound& compound);

    Program& program;
    ResourceInstance& inst;
    GraphEvaluator& graph;
    std::string_view data_;
    BitReader& reader_;
    std::string error_;
};

bool LayoutDecoder::fail(std::string message, yy::location loc)
{
    if(error_.empty())
    {
        std::ostringstream out;
        // Locations may outlive the lexer's filename string. Do not
        // dereference loc.begin.filename here.
        if(loc.begin.line > 0)
            out << loc.begin.line << ":" << loc.begin.column << ": ";
        out << message;
        error_ = out.str();
    }
    return false;
}

std::uint64_t LayoutDecoder::readBitsAt(std::uint64_t position,
                                        unsigned width, yy::location loc)
{
    std::uint64_t value = 0;
    if(width == 0 || width > 64
       || position + width > data_.size() * 8
       || !reader_.peekBits(static_cast<std::size_t>(position), width, value))
    {
        fail("resource is too short for a field", std::move(loc));
        return 0;
    }
    return value;
}

std::string LayoutDecoder::matchNamedValue(const SimpleField& field,
                                           const Scope& scope,
                                           std::uint64_t value,
                                           unsigned width) const
{
    if(width == 0)
        return {};

    std::uint32_t mask = width >= 32
                             ? std::uint32_t{0xFFFFFFFFu}
                             : ((std::uint32_t{1} << width) - 1);
    std::uint32_t bits = static_cast<std::uint32_t>(value) & mask;

    for(const auto& named : field.namedValues)
    {
        try
        {
            Value namedValue = evalConstExpr(program, named.second, scope);
            if(isInt(namedValue)
               && (static_cast<std::uint32_t>(asInt(namedValue)) & mask) == bits)
                return named.first;
        }
        catch(const EvalError&)
        {
            // A named value that is not a constant cannot match.
        }
    }
    return {};
}

ExprId LayoutDecoder::addInt(std::int32_t value, yy::location loc)
{
    Expr e;
    e.kind = ExprKind::IntLit;
    e.loc = std::move(loc);
    e.intValue = value;
    return program.exprs.add(std::move(e));
}

ExprId LayoutDecoder::addString(std::string value, yy::location loc)
{
    Expr e;
    e.kind = ExprKind::StringLit;
    e.loc = std::move(loc);
    e.text = std::move(value);
    return program.exprs.add(std::move(e));
}

ExprId LayoutDecoder::addIdentifier(std::string name, yy::location loc)
{
    Expr e;
    e.kind = ExprKind::Identifier;
    e.loc = std::move(loc);
    e.text = std::move(name);
    return program.exprs.add(std::move(e));
}

void LayoutDecoder::addValueItem(DataCompound& compound, ExprId expr,
                                 yy::location loc)
{
    DataItem item;
    item.kind = DataItemKind::Expr;
    item.expr = expr;
    item.loc = std::move(loc);

    DataToken token;
    token.kind = DataTokenKind::Item;
    token.item = std::move(item);
    compound.tokens.push_back(std::move(token));
}

void LayoutDecoder::addCompoundItem(DataCompound& compound, DataId data,
                                    yy::location loc)
{
    DataItem item;
    item.kind = DataItemKind::Compound;
    item.compound = data;
    item.loc = std::move(loc);

    DataToken token;
    token.kind = DataTokenKind::Item;
    token.item = std::move(item);
    compound.tokens.push_back(std::move(token));
}

bool LayoutDecoder::decodeFields(IdList<FieldTag> fields, NodeId parent,
                                 DataCompound& compound)
{
    // The root carries one extra child: the implicit trailing `align byte`.
    std::uint32_t expected = fields.count;
    if(parent == inst.root && inst.rootPadding.valid())
        ++expected;

    if(inst.childCount(parent) != expected)
        return fail("layout does not match the schema",
                    inst.nodes[parent].loc);

    for(std::uint32_t i = 0; i < fields.count; ++i)
    {
        FieldId id = program.fieldAt(fields, i);
        const Field& field = program.field(id);
        NodeId node = inst.child(parent, i);

        if(auto simple = std::get_if<SimpleField>(&field))
        {
            Scope scope;
            scope.field = id;
            if(!decodeSimple(*simple, node, scope, compound))
                return false;
        }
        else if(std::holds_alternative<LabelField>(field)
                || std::holds_alternative<FillField>(field))
        {
            // Zero-size or filler content; it contributes to the layout but
            // not to the data tree.
        }
        else if(auto array = std::get_if<ArrayField>(&field))
        {
            return fail("array fields are not supported by the layout decoder",
                        array->loc);
        }
        else if(auto sw = std::get_if<SwitchField>(&field))
        {
            if(!decodeSwitch(*sw, node, compound))
                return false;
        }
    }
    return true;
}

bool LayoutDecoder::decodeSimple(const SimpleField& field, NodeId node,
                                 const Scope& scope, DataCompound& compound)
{
    if(field.type == SimpleType::Point || field.type == SimpleType::Rect)
        return decodeCompound(field, node, compound);

    if(field.value.valid())
        return true; // Constant field: it occupies bits but emits nothing.

    if(field.type == SimpleType::Char)
    {
        std::uint64_t value = readBitsAt(graph.startOf(node), 8, field.loc);
        std::string text(1, static_cast<char>(value & 0xFF));
        addValueItem(compound, addString(std::move(text), field.loc),
                     field.loc);
        return true;
    }

    if(isStringType(field.type))
    {
        if(field.type == SimpleType::String)
        {
            // A fixed-width string without a prefix is decoded from a known
            // size.
            std::uint64_t bits = graph.sizeOf(node);
            if(bits % 8 != 0)
                return fail("string field is not byte-aligned", field.loc);

            std::uint64_t position = graph.startOf(node);
            std::string text;
            text.reserve(static_cast<std::size_t>(bits / 8));
            for(std::uint64_t i = 0; i < bits / 8; ++i)
                text.push_back(static_cast<char>(
                    readBitsAt(position + i * 8, 8, field.loc) & 0xFF));
            addValueItem(compound, addString(std::move(text), field.loc),
                         field.loc);
            return true;
        }

        if(field.type == SimpleType::PString
           || field.type == SimpleType::WString)
        {
            unsigned prefixBits =
                field.type == SimpleType::PString ? 8 : 16;
            std::uint64_t bits = graph.sizeOf(node);
            if(bits % 8 != 0 || bits < prefixBits)
                return fail("string field is not byte-aligned", field.loc);

            std::uint64_t position = graph.startOf(node);
            std::uint64_t prefix =
                readBitsAt(position, prefixBits, field.loc);
            std::uint64_t area = bits / 8 - prefixBits / 8;

            // A declared width bounds the value; a longer prefix is clamped.
            std::uint64_t length = std::min<std::uint64_t>(prefix, area);
            std::string text;
            text.reserve(static_cast<std::size_t>(length));
            for(std::uint64_t i = 0; i < length; ++i)
            {
                text.push_back(static_cast<char>(
                    readBitsAt(position + prefixBits + i * 8, 8, field.loc)
                    & 0xFF));
            }
            addValueItem(compound, addString(std::move(text), field.loc),
                         field.loc);
            return true;
        }

        if(field.type == SimpleType::CString)
        {
            // The field is the whole area. A declared width is the content
            // area, so the value is the bytes up to the last non-NUL; an
            // undeclared field was sized by its terminator, so this removes
            // exactly the terminator. Embedded NULs are content, as in Apple's
            // DeRez.
            std::uint64_t bits = graph.sizeOf(node);
            if(bits % 8 != 0)
                return fail("string field is not byte-aligned", field.loc);

            std::uint64_t position = graph.startOf(node);
            std::string text;
            text.reserve(static_cast<std::size_t>(bits / 8));
            for(std::uint64_t i = 0; i < bits / 8; ++i)
                text.push_back(static_cast<char>(
                    readBitsAt(position + i * 8, 8, field.loc) & 0xFF));

            while(!text.empty() && text.back() == '\0')
                text.pop_back();
            addValueItem(compound, addString(std::move(text), field.loc),
                         field.loc);
            return true;
        }

        return fail("string type is not supported by the layout decoder",
                    field.loc);
    }

    const IntFieldData& data = intData(inst.nodes[node]);
    std::int32_t signedWidth = graph.forceInt(data.width);
    if(signedWidth <= 0)
        return fail("invalid field width", field.loc);

    std::uint64_t value = readBitsAt(graph.startOf(node),
                                     static_cast<unsigned>(signedWidth),
                                     field.loc);

    std::int32_t decoded;
    if(field.type == SimpleType::Boolean)
        decoded = static_cast<std::int32_t>(value & 1);
    else if(field.attrs & AttrUnsigned)
        decoded = static_cast<std::int32_t>(value);
    else
        decoded = signExtend(value, static_cast<unsigned>(signedWidth));

    std::string name = matchNamedValue(field, scope, value,
                                       static_cast<unsigned>(signedWidth));
    if(!name.empty())
        addValueItem(compound, addIdentifier(std::move(name), field.loc),
                     field.loc);
    else
        addValueItem(compound, addInt(decoded, field.loc), field.loc);
    return true;
}

bool LayoutDecoder::decodeCompound(const SimpleField& field, NodeId node,
                                   DataCompound& compound)
{
    unsigned count = field.type == SimpleType::Rect ? 4 : 2;
    if(field.value.valid())
        return true;

    std::uint64_t position = graph.startOf(node);
    DataCompound values;
    for(unsigned i = 0; i < count; ++i)
    {
        std::uint64_t value = readBitsAt(position + i * 16, 16, field.loc);
        addValueItem(values, addInt(signExtend(value, 16), field.loc),
                     field.loc);
    }

    DataId id = program.data.add(std::move(values));
    addCompoundItem(compound, id, field.loc);
    return true;
}

bool LayoutDecoder::decodeSwitch(const SwitchField& field, NodeId node,
                                 DataCompound& compound)
{
    // The selected case is part of the layout node: a switch move replaced the
    // hole with a sequence that records which case it is.
    std::uint32_t index = noCase;
    if(const auto *seq = std::get_if<SequenceData>(&inst.nodes[node].payload))
        index = seq->caseIndex;
    if(index >= field.cases.size())
        return fail("switch branch was not selected", field.loc);

    const SwitchCase& selected = field.cases[index];
    DataCompound body;
    if(!decodeFields(selected.fields, node, body))
        return false;

    DataItem item;
    item.kind = DataItemKind::Case;
    item.tag = selected.name;
    item.caseBody = program.data.add(std::move(body));
    item.loc = selected.loc;

    DataToken token;
    token.kind = DataTokenKind::Item;
    token.item = std::move(item);
    compound.tokens.push_back(std::move(token));
    return true;
}

// ---------------------------------------------------------------------------
// Move search
//
// A move is one decision that advances the layout. The only kind so far fills
// a switch hole with one of its cases. A switch's alternatives are complete:
// every case is known from the schema, so exhausting them for a decision
// proves that no branch of it fits.
//
// The search is translation-local: the driver constructs one per resource run.
// It is not an architectural component.
// ---------------------------------------------------------------------------

struct SwitchMove
{
    NodeId hole = noNode;
    std::uint32_t caseIndex = 0;
};

struct Move
{
    std::variant<SwitchMove> payload;
};

// The alternatives of one decision point, in deterministic (schema) order.
struct Choice
{
    std::vector<Move> alternatives;
};

// Every executed move is one step. The limit exists for finite but
// exponential layouts, not to bound ordinary schemas.
constexpr std::size_t maxSearchMoves = 4096;

struct SearchLimit : std::runtime_error
{
    SearchLimit() : std::runtime_error("switch search limit reached") {}
};

class Search
{
public:
    Search(ResourceInstance& inst, Journal& journal, GraphEvaluator& graph,
           LayoutBuilder& builder);

    // Fill every hole a move can decide, recursing through the choices. False
    // means no branch of some decision fits and error() holds the last failure;
    // a throw is a failure outside any decision, or the budget.
    bool run();

    const std::string& error() const { return lastError; }

private:
    void collectChoices(NodeId node, std::vector<Choice>& choices) const;
    void execute(const Move& move);

    ResourceInstance& inst;
    Journal& journal;
    GraphEvaluator& graph;
    LayoutBuilder& builder;
    std::size_t moves = 0;
    std::string lastError;
};

Search::Search(ResourceInstance& inst, Journal& journal, GraphEvaluator& graph,
               LayoutBuilder& builder)
    : inst(inst), journal(journal), graph(graph), builder(builder)
{}

bool Search::run()
{
    for(;;)
    {
        // Settle after the previous move. A contradiction aborts this branch; a
        // stalled value does not disprove it, though for control flow it ends
        // the attempt the same way. The difference is what the final message
        // claims.
        graph.apply(journal.takePendingEquations());

        std::vector<Choice> choices;
        collectChoices(inst.root, choices);

        const Choice* forced = nullptr;
        const Choice* branching = nullptr;
        for(const Choice& choice : choices)
        {
            if(choice.alternatives.empty())
                continue;
            if(choice.alternatives.size() == 1)
            {
                if(!forced)
                    forced = &choice;
            }
            else if(!branching)
                branching = &choice;
        }

        if(forced)
        {
            // Forced by the current facts, and the set is complete: no choice
            // frame. Its failure propagates to the enclosing decision.
            if(++moves > maxSearchMoves)
                throw SearchLimit();
            execute(forced->alternatives.front());
            continue;
        }

        if(!branching)
            return true;   // no moves left: the layout is complete

        for(const Move& move : branching->alternatives)
        {
            if(++moves > maxSearchMoves)
                throw SearchLimit();

            journal.checkpoint();
            try
            {
                execute(move);
                if(run())
                    return true;
            }
            catch(const EvalError& e)
            {
                lastError = e.what();
            }
            journal.rollback();
        }
        return false;
    }
}

void Search::collectChoices(NodeId node, std::vector<Choice>& choices) const
{
    const Node& current = inst.nodes[node];
    if(const auto *hole = std::get_if<SwitchHoleData>(&current.payload))
    {
        const auto& field = std::get<SwitchField>(inst.field(hole->sw));

        Choice choice;
        choice.alternatives.reserve(field.cases.size());
        for(std::uint32_t i = 0; i < field.cases.size(); ++i)
            choice.alternatives.push_back(Move{SwitchMove{node, i}});
        choices.push_back(std::move(choice));
        return;
    }

    for(std::uint32_t i = 0; i < current.children.count; ++i)
        collectChoices(inst.child(node, i), choices);
}

void Search::execute(const Move& move)
{
    const SwitchMove& sw = std::get<SwitchMove>(move.payload);

    // Instantiating the case allocates nodes, which may reallocate the arena:
    // copy everything taken from the hole first. The field lives in the
    // program, which a move never mutates.
    const Node& hole = inst.nodes[sw.hole];
    NodeId parent = hole.parent;
    SymId start = hole.start;
    SymId end = hole.end;
    FieldId fieldId = std::get<SwitchHoleData>(hole.payload).sw;
    const SwitchField& field = std::get<SwitchField>(inst.field(fieldId));

    NodeId replacement =
        builder.instantiateSwitchCase(field, sw.caseIndex, start, end);
    replaceChild(inst, journal, parent, sw.hole, replacement);
}

} // namespace

DecodeResult decodeResource(Program& program, const TypeDefinition& type,
                            std::string_view data, bool assumeByteAlignedEnd,
                            std::size_t maxBytes)
{
    DecodeResult result;

    if(data.size() > maxBytes)
    {
        result.error = "resource is larger than the configured limit";
        return result;
    }

    std::uint64_t resourceBits = static_cast<std::uint64_t>(data.size()) * 8;
    if(resourceBits
       > static_cast<std::uint64_t>(std::numeric_limits<std::int32_t>::max()))
    {
        result.error = "resource is too large for the layout model";
        return result;
    }

    ResourceInstance inst;
    inst.program = &program;
    inst.maxBits = maxBytes > std::numeric_limits<std::size_t>::max() / 8
                       ? std::numeric_limits<std::size_t>::max()
                       : maxBytes * 8;

    Journal journal(inst);

    DataCompound compound;
    try
    {
        LayoutBuilder builder(inst, journal, resourceBits,
                              assumeByteAlignedEnd);
        builder.build(type);

        BitReader reader(data);
        BlobBitSource bits(reader);
        GraphEvaluator graph(inst, bits, journal);
        LayoutDecoder decoder(program, inst, graph, data, reader);

        Search search(inst, journal, graph, builder);
        if(!search.run())
        {
            result.error = search.error().empty()
                               ? "no switch branch fits the resource"
                               : search.error();
            return result;
        }

        if(!decoder.decode(type, compound))
        {
            result.error = decoder.error().empty() ? "decoder failed"
                                                   : decoder.error();
            return result;
        }

        // The implicit trailing `align byte` accounts for the final partial
        // byte, which must be zero. Without it the fields already end at the
        // resource end.
        if(inst.rootPadding.valid())
        {
            std::uint64_t paddingBits = graph.sizeOf(inst.rootPadding);
            if(paddingBits > 0)
            {
                std::uint64_t padding = 0;
                if(!reader.peekBits(
                       static_cast<std::size_t>(
                           graph.startOf(inst.rootPadding)),
                       static_cast<unsigned>(paddingBits), padding)
                   || padding != 0)
                {
                    result.error = "non-zero padding after decoding";
                    return result;
                }
            }
        }
    }
    catch(const EvalError& e)
    {
        result.error = e.what();
        return result;
    }
    catch(const std::exception& e)
    {
        result.error = e.what();
        return result;
    }

    DataId body = program.data.add(std::move(compound));

    std::ostringstream compileErrors;
    CompileResult compiled = compileResource(
        program, type, body,
        [&](const Diagnostic& diagnostic)
        {
            compileErrors << diagnostic << '\n';
        },
        maxBytes);

    if(!compiled.ok)
    {
        fprintf(stderr, "DEBUG: round-trip compile failed: %s\n",
                compileErrors.str().c_str());
        result.error = "round-trip compile failed";
        std::string details = compileErrors.str();
        if(!details.empty())
            result.error += ": " + details;
        return result;
    }

    if(compiled.data != std::string(data))
    {
        result.error = "round-trip verification failed";
        return result;
    }

    result.ok = true;
    result.body = body;
    return result;
}
