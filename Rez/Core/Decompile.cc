#include "Core/Decompile.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <exception>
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
#include "Core/Overloads.h"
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
        // The decoder is retried once per branch, so a failed attempt must not
        // leave a message for the next one.
        error_.clear();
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
    bool decodeArray(const ArrayField& field, NodeId node,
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
            if(!decodeArray(*array, node, compound))
                return false;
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

bool LayoutDecoder::decodeArray(const ArrayField& field, NodeId node,
                                DataCompound& compound)
{
    // A decided array is a sequence of elements, each a sequence of the element
    // schema; the tail is gone by then.
    if(!std::holds_alternative<SequenceData>(inst.nodes[node].payload))
        return fail("array was not decided", field.loc);

    DataCompound elements;
    for(std::uint32_t i = 0; i < inst.nodes[node].children.count; ++i)
    {
        NodeId element = inst.child(node, i);
        if(!std::holds_alternative<SequenceData>(inst.nodes[element].payload))
            return fail("array element is not a sequence",
                        inst.nodes[element].loc);
        if(!decodeFields(field.fields, element, elements))
            return false;

        // Terminate the element. Elements with values would be delimited by the
        // next one anyway, but an element whose fields are all constant emits
        // nothing, and only a terminator carries its position.
        elements.tokens.push_back(DataToken{DataTokenKind::Semicolon, {}});
    }

    DataItem item;
    item.kind = DataItemKind::Compound;
    item.compound = program.data.add(std::move(elements));
    item.loc = field.loc;

    DataToken token;
    token.kind = DataTokenKind::Item;
    token.item = std::move(item);
    compound.tokens.push_back(std::move(token));
    return true;
}

// ---------------------------------------------------------------------------
// Move search
//
// A decision that advances the layout is a `Choice`; one alternative of it is
// a move. A switch decision fills its hole with one of its cases; an array
// decision either closes its tail or realizes one more element. Both
// enumerations are complete, so exhausting the alternatives of a decision
// proves that no branch of it fits.
//
// The search is translation-local: the driver constructs one per resource run.
// It is not an architectural component.
// ---------------------------------------------------------------------------

// An unresolved switch branch; every case is one alternative.
struct SwitchChoice
{
    NodeId hole = noNode;
};

// An array whose tail is not realized yet. With an unknown count the
// alternatives are nil and cons; with a known count there is one, which
// realizes what is missing and closes.
struct ArrayChoice
{
    NodeId hole = noNode;   // the tail; its parent is the array node
};

// One decision, with the fields every kind shares. `count` is the total number
// of alternatives, not how many are left to try; the loop tracks the index.
struct Choice
{
    std::uint32_t count = 0;
    bool exhaustive = false;   // these are all the alternatives there are
    std::variant<SwitchChoice, ArrayChoice> payload;
};

// Taking a move is safe when it can be made at any time: the decision offers
// exactly one alternative and the enumeration is complete, so there is nothing
// to fall back to. The last alternative of a set that offered several is never
// safe, because taking it earlier would have been an arbitrary pick.
bool isSafe(const Choice& choice)
{
    return choice.exhaustive && choice.count == 1;
}

// Is the decision still applicable? A decided hole is detached from the tree,
// which the journal restores on rollback.
bool isViable(const Choice& choice, const ResourceInstance& inst)
{
    NodeId hole =
        std::visit([](const auto& c) { return c.hole; }, choice.payload);
    return inst.nodes[hole].parent.valid();
}

// Lower runs first. A wrong switch branch usually dies in the settle that
// follows the move, because each case carries its key constant; an array
// decision may have to search element by element.
int priority(const Choice& choice)
{
    return std::holds_alternative<SwitchChoice>(choice.payload) ? 0 : 1;
}

// What one scan found, in document order. The tentative list keeps that order,
// so choices of equal priority are tried in document order.
struct Choices
{
    std::vector<Choice> safe;
    std::vector<Choice> tentative;
};

// Every tentative alternative is one branch. Safe moves fall out of the state,
// so they need no budget; the limit exists for finite but exponential layouts.
constexpr std::size_t maxSearchBranches = 4096;

struct SearchLimit : std::runtime_error
{
    SearchLimit() : std::runtime_error("search limit reached") {}
};

class Search
{
public:
    Search(ResourceInstance& inst, Journal& journal, GraphEvaluator& graph,
           LayoutBuilder& builder, Program& program,
           const TypeDefinition& type, LayoutDecoder& decoder);

    // Apply moves until none remain, exploring alternatives as needed. Returns
    // the reconstructed data tree, or nothing when every alternative of some
    // decision led nowhere. A throw is a failure outside any decision, or the
    // budget.
    std::optional<DataId> run();

private:
    // Collect the decisions the layout currently offers. Alternatives are not
    // enumerated; execute() takes an index.
    void scan(NodeId node, Choices& choices) const;

    // Take alternative `index` of `choice`, which must be viable.
    void execute(const Choice& choice, std::uint32_t index);
    void executeSwitch(const SwitchChoice& choice, std::uint32_t index);
    void executeArray(const ArrayChoice& choice, std::uint32_t index);

    // Realize one element at the tail's start and replace the tail with the
    // element and a new tail; returns the new tail.
    NodeId growArray(NodeId arrayId, FieldId arrayField, NodeId tail);

    // Assert that the tail is empty, pin the count to the realized elements and
    // turn the array node into a sequence.
    void closeArray(NodeId arrayId, NodeId tail);

    // Reconstruct the data tree from the current layout. A layout that is not
    // complete is a failure of this branch, not an error: it only means that
    // these moves did not resolve the resource.
    std::optional<DataId> reconstruct();

    ResourceInstance& inst;
    Journal& journal;
    GraphEvaluator& graph;
    LayoutBuilder& builder;
    Program& program;
    const TypeDefinition& type;
    LayoutDecoder& decoder;
    std::size_t branches = 0;
};

Search::Search(ResourceInstance& inst, Journal& journal, GraphEvaluator& graph,
               LayoutBuilder& builder, Program& program,
               const TypeDefinition& type, LayoutDecoder& decoder)
    : inst(inst), journal(journal), graph(graph), builder(builder),
      program(program), type(type), decoder(decoder)
{}

std::optional<DataId> Search::reconstruct()
{
    // The decoder appends the trees it builds to the shared pool, so a failed
    // attempt has to drop them again. No surviving id refers past the
    // watermark.
    std::uint32_t watermark = program.data.size();
    DataCompound compound;

    try
    {
        if(decoder.decode(type, compound))
            return program.data.add(std::move(compound));
    }
    catch(const EvalError&)
    {
        // An unknown position or value, or a contradiction: this branch yields
        // nothing.
    }

    program.data.truncate(watermark);
    return std::nullopt;
}

std::optional<DataId> Search::run()
{
    for(;;)
    {
        // Settle after the previous move. A contradiction aborts this branch; a
        // stalled value does not disprove it, but for control flow it also ends
        // the attempt: either way this branch yields nothing.
        graph.apply(journal.takePendingEquations());

        Choices choices;
        scan(inst.root, choices);

        // Take every safe move this scan found. They are forced, so applying
        // one cannot invalidate another; the check is for kinds that will
        // depend on symbols.
        bool applied = false;
        for(const Choice& choice : choices.safe)
        {
            if(!isViable(choice, inst))
                continue;
            execute(choice, 0);
            applied = true;
        }
        if(applied)
            continue;   // those moves may have created new decisions

        if(choices.tentative.empty())
        {
            // No moves left. The layout may still be incomplete, which fails
            // this branch rather than producing an error.
            return reconstruct();
        }

        const Choice* chosen = &choices.tentative.front();
        for(const Choice& choice : choices.tentative)
            if(priority(choice) < priority(*chosen))
                chosen = &choice;

        for(std::uint32_t index = 0; index < chosen->count; ++index)
        {
            if(++branches > maxSearchBranches)
                throw SearchLimit();

            journal.checkpoint();
            try
            {
                execute(*chosen, index);
                if(auto body = run())
                    return body;
            }
            catch(const EvalError&)
            {
                // This branch does not fit; try the next alternative.
            }
            journal.rollback();
        }
        return std::nullopt;
    }
}

void Search::scan(NodeId node, Choices& choices) const
{
    const Node& current = inst.nodes[node];
    if(const auto *hole = std::get_if<SwitchHoleData>(&current.payload))
    {
        const auto& field = std::get<SwitchField>(inst.field(hole->sw));
        if(field.cases.empty())
            return;   // nothing to take; the reconstruction will fail

        Choice choice =
            Choice{static_cast<std::uint32_t>(field.cases.size()), true,
                   SwitchChoice{node}};
        if(isSafe(choice))
            choices.safe.push_back(choice);
        else
            choices.tentative.push_back(choice);
        return;
    }

    if(const auto *array = std::get_if<ArrayData>(&current.payload))
    {
        if(current.children.count == 0)
            return;   // malformed: no tail; the reconstruction will fail

        // The tail is always the last child, after the realized elements. A
        // count that is already a fact leaves nothing to choose.
        NodeId tail = inst.child(node, current.children.count - 1);
        bool known = inst.syms[array->count].state == SymState::Known;
        Choice choice = Choice{known ? 1u : 2u, true, ArrayChoice{tail}};
        if(isSafe(choice))
            choices.safe.push_back(choice);
        else
            choices.tentative.push_back(choice);

        // Elements realized so far may hold decisions of their own.
    }

    for(std::uint32_t i = 0; i < current.children.count; ++i)
        scan(inst.child(node, i), choices);
}

void Search::execute(const Choice& choice, std::uint32_t index)
{
    std::visit(
        overloads{
            [&](const SwitchChoice& sw) { executeSwitch(sw, index); },
            [&](const ArrayChoice& ar) { executeArray(ar, index); },
        },
        choice.payload);
}

void Search::executeSwitch(const SwitchChoice& choice, std::uint32_t index)
{
    // Instantiating the case allocates nodes, which may reallocate the arena:
    // copy everything taken from the hole first. The field lives in the
    // program, which a move never mutates.
    const Node& hole = inst.nodes[choice.hole];
    NodeId parent = hole.parent;
    SymId start = hole.start;
    SymId end = hole.end;
    FieldId fieldId = std::get<SwitchHoleData>(hole.payload).sw;
    const SwitchField& field = std::get<SwitchField>(inst.field(fieldId));

    NodeId replacement = builder.instantiateSwitchCase(field, index, start, end);
    replaceChild(inst, journal, parent, choice.hole, replacement);
}

void Search::executeArray(const ArrayChoice& choice, std::uint32_t index)
{
    // Everything taken from the tree first: growing allocates nodes and the
    // arenas reallocate.
    NodeId arrayId = inst.nodes[choice.hole].parent;
    ArrayData data = std::get<ArrayData>(inst.nodes[arrayId].payload);
    NodeId tail = choice.hole;

    if(inst.syms[data.count].state == SymState::Known)
    {
        // The count is a fact in this branch, so there is nothing to choose:
        // realize what is missing and close. Settling after each element lets
        // the tail's bound reject an element that does not fit before the loop
        // can grow past it.
        graph.apply(journal.takePendingEquations());
        std::int32_t target = graph.forceInt(data.count);
        for(;;)
        {
            std::int32_t realized =
                static_cast<std::int32_t>(inst.nodes[arrayId].children.count)
                - 1;
            if(realized >= target)
                break;
            tail = growArray(arrayId, data.array, tail);
            graph.apply(journal.takePendingEquations());
        }
        closeArray(arrayId, tail);
        return;
    }

    if(index == 0)
        closeArray(arrayId, tail);
    else
        growArray(arrayId, data.array, tail);
}

NodeId Search::growArray(NodeId arrayId, FieldId arrayField, NodeId tail)
{
    // Values first: instantiating allocates nodes and the arenas reallocate.
    yy::location loc = inst.nodes[tail].loc;
    SymId start = inst.nodes[tail].start;
    SymId end = inst.nodes[tail].end;
    // Elements are realized left to right, so the subscript is one-based.
    std::uint32_t index = inst.nodes[arrayId].children.count;

    NodeId element = builder.instantiateArrayElement(arrayField, index, start);
    SymId elementEnd = inst.nodes[element].end;
    NodeId newTail = builder.instantiateArrayHole(elementEnd, end, loc);

    std::array<NodeId, 2> replacements{element, newTail};
    replaceChild(inst, journal, arrayId, tail, replacements);
    return newTail;
}

void Search::closeArray(NodeId arrayId, NodeId tail)
{
    ArrayData data = std::get<ArrayData>(inst.nodes[arrayId].payload);
    yy::location loc = inst.nodes[arrayId].loc;
    std::uint32_t realized = inst.nodes[arrayId].children.count - 1;

    // The tail must be empty, and the count becomes the realized number. Both
    // are facts the next settle confirms against everything else.
    journal.addEquation(CConstant{Value{std::int32_t{0}}},
                        {inst.nodes[tail].size}, loc);
    journal.addEquation(
        CConstant{Value{static_cast<std::int32_t>(realized)}}, {data.count},
        loc);

    // The tail leaves the tree and the array becomes the sequence Rez would
    // have produced.
    replaceChild(inst, journal, arrayId, tail, std::span<const NodeId>());
    Node updated = inst.nodes[arrayId];
    updated.payload = SequenceData{};
    journal.setNode(arrayId, std::move(updated));
}

// Enough context for a human to see what went wrong without dumping a whole
// resource into the output.
constexpr std::size_t mismatchWindow = 8;

std::string_view windowFrom(std::string_view bytes, std::size_t offset)
{
    if(offset >= bytes.size())
        return {};
    return bytes.substr(offset, std::min(mismatchWindow, bytes.size() - offset));
}

DecodeMismatch describeMismatch(std::string_view expected,
                                std::string_view actual)
{
    DecodeMismatch mismatch;
    mismatch.expectedSize = expected.size();
    mismatch.actualSize = actual.size();

    std::size_t common = std::min(expected.size(), actual.size());
    while(mismatch.offset < common
          && expected[mismatch.offset] == actual[mismatch.offset])
        ++mismatch.offset;

    if(mismatch.offset < common)
    {
        unsigned char difference = static_cast<unsigned char>(
            expected[mismatch.offset] ^ actual[mismatch.offset]);
        while((difference & 0x80) == 0)
        {
            difference = static_cast<unsigned char>(difference << 1);
            ++mismatch.bit;
        }
    }

    mismatch.expected = std::string(windowFrom(expected, mismatch.offset));
    mismatch.actual = std::string(windowFrom(actual, mismatch.offset));
    return mismatch;
}

} // namespace

DecodeResult decodeResource(Program& program, const TypeDefinition& type,
                            std::string_view data, bool assumeByteAlignedEnd)
{
    DecodeResult result;

    std::uint64_t resourceBits = static_cast<std::uint64_t>(data.size()) * 8;

    ResourceInstance inst;
    inst.program = &program;

    Journal journal(inst);

    std::optional<DataId> decodedBody;
    try
    {
        LayoutBuilder builder(inst, journal, resourceBits,
                              assumeByteAlignedEnd);
        builder.build(type);

        BitReader reader(data);
        BlobBitSource bits(reader);
        GraphEvaluator graph(inst, bits, journal);
        LayoutDecoder decoder(program, inst, graph, data, reader);

        Search search(inst, journal, graph, builder, program, type, decoder);
        decodedBody = search.run();
        if(!decodedBody)
        {
            result.error = "no interpretation of the resource was found";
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
                    result.body = *decodedBody;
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

    std::ostringstream compileErrors;
    CompileResult compiled = compileResource(
        program, type, *decodedBody,
        [&](const Diagnostic& diagnostic)
        {
            compileErrors << diagnostic << '\n';
        });

    if(!compiled.ok)
    {
        result.body = *decodedBody;
        result.error = "round-trip compile failed";
        std::string details = compileErrors.str();
        if(!details.empty())
            result.error += ": " + details;
        return result;
    }

    if(compiled.data != std::string(data))
    {
        result.body = *decodedBody;
        result.error = "round-trip verification failed";
        result.mismatch = describeMismatch(compiled.data, data);
        return result;
    }

    result.ok = true;
    result.body = *decodedBody;
    return result;
}
