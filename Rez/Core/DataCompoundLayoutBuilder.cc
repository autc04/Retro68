#include "Core/DataCompoundLayoutBuilder.h"

#include "Core/GraphBuild.h"
#include "Core/Journal.h"

#include <utility>
#include <variant>

namespace
{

[[noreturn]] void fail(std::string message, yy::location loc)
{
    throw EvalError(std::move(message), std::move(loc));
}

} // namespace

// ---------------------------------------------------------------------------
// Cursor
// ---------------------------------------------------------------------------

bool Cursor::atEnd() const
{
    return !tokens || pos >= tokens->size();
}

bool Cursor::isComma() const
{
    return !atEnd() && (*tokens)[pos].kind == DataTokenKind::Comma;
}

bool Cursor::isSemicolon() const
{
    return !atEnd() && (*tokens)[pos].kind == DataTokenKind::Semicolon;
}

void Cursor::skipSeparators()
{
    while(!atEnd()
          && ((*tokens)[pos].kind == DataTokenKind::Comma
              || (*tokens)[pos].kind == DataTokenKind::Semicolon))
        ++pos;
}

const DataItem& Cursor::takeItem(yy::location loc)
{
    skipSeparators();
    if(atEnd())
        fail("not enough values specified", std::move(loc));
    return (*tokens)[pos++].item;
}

const DataItem& Cursor::takeItemInElement(yy::location loc)
{
    while(isComma())
        ++pos;
    if(atEnd() || isSemicolon())
        fail("not enough values specified", std::move(loc));
    return (*tokens)[pos++].item;
}

void Cursor::consumeDelimiter()
{
    if(!atEnd() && (isComma() || isSemicolon()))
        ++pos;
}

// ---------------------------------------------------------------------------
// DataCompoundLayoutBuilder
// ---------------------------------------------------------------------------

DataCompoundLayoutBuilder::DataCompoundLayoutBuilder(ResourceInstance& inst,
                                                     Journal& journal,
                                                     DataId body)
    : LayoutBuilder(inst, journal), body(body),
      cur{&inst.data(body).tokens, 0}
{}

yy::location DataCompoundLayoutBuilder::rootLocation(const TypeDefinition&)
{
    return cur.atEnd() ? yy::location() : cur.tokens->at(cur.pos).item.loc;
}

const DataItem& DataCompoundLayoutBuilder::takeItem(bool inElement,
                                                    yy::location loc)
{
    return inElement ? cur.takeItemInElement(std::move(loc))
                     : cur.takeItem(std::move(loc));
}

ExprId DataCompoundLayoutBuilder::takeValue(const SimpleField& f, ScopeId,
                                            bool inElement)
{
    if(f.value.valid())
        return f.value;

    const DataItem& item = takeItem(inElement, f.loc);
    if(item.kind != DataItemKind::Expr && item.kind != DataItemKind::Compound)
        fail("case value where a value was expected", item.loc);
    if(item.kind != DataItemKind::Expr)
        fail(isStringType(f.type)
                 ? "compound value where a string was expected"
                 : "compound value where an integer was expected",
             item.loc);
    return item.expr;
}

std::vector<ExprId> DataCompoundLayoutBuilder::takeCompound(const SimpleField& f,
                                                            ScopeId scope,
                                                            bool inElement)
{
    if(!f.value.valid())
    {
        const DataItem& item = takeItem(inElement, f.loc);
        if(item.kind != DataItemKind::Expr
           && item.kind != DataItemKind::Compound)
            fail("case value where a value was expected", item.loc);

        if(item.kind == DataItemKind::Compound)
            return compoundComponents(item.compound, item.loc);

        ExprId resolved = resolveNamedValue(item.expr, scope, 0);
        const Expr& e = inst.expr(resolved);
        if(e.kind != ExprKind::Compound)
            fail("expected a compound value", item.loc);
        return e.args;
    }

    ExprId resolved = resolveNamedValue(f.value, scope, 0);
    const Expr& e = inst.expr(resolved);
    if(e.kind != ExprKind::Compound)
        fail("expected a compound value", f.loc);
    return e.args;
}

NodeId DataCompoundLayoutBuilder::instantiateArray(FieldId fieldId,
                                                   const ArrayField& f,
                                                   bool inElement, SymId start,
                                                   SymId end)
{
    const DataItem& item = takeItem(inElement, f.loc);
    if(item.kind != DataItemKind::Compound)
        fail("expected { ... } for array " + f.name, item.loc);

    const std::vector<DataToken>& tokens = inst.data(item.compound).tokens;
    Cursor saved = cur;
    cur = Cursor{&tokens, 0};

    std::vector<std::int32_t> savedPath = path;
    std::map<std::string, std::int32_t> savedIndices = indices;

    // The count symbol exists before the elements are lowered, so an element
    // expression can refer to it; the realized count pins it below.
    SymId countSym = makeCountSym(f.name, f.loc);

    std::vector<NodeId> elements;
    std::uint32_t slots = countSlots(f.fields);

    // The element count is only known as the stream is consumed, so each
    // element gets a fresh trailing boundary. The last one is linked to the
    // array's end below.
    SymId elementStart = start;
    auto nextBoundary = [&]()
    {
        SymId boundary = bareSym(f.loc);
        elements.push_back(
            instantiateFields(f.fields, true, elementStart, boundary, f.loc));
        elementStart = boundary;
    };

    if(slots == 0)
    {
        // All-constant elements: the separators alone determine the count.
        std::uint32_t commas = 0, semis = 0;
        for(const DataToken& token : tokens)
        {
            if(token.kind == DataTokenKind::Item)
                fail("extra value specified", token.item.loc);
            if(token.kind == DataTokenKind::Comma)
                ++commas;
            else if(token.kind == DataTokenKind::Semicolon)
                ++semis;
        }

        std::uint32_t count =
            semis > 0 ? semis : (commas > 0 ? commas + 1 : 0);
        for(std::uint32_t i = 0; i < count; ++i)
        {
            path = savedPath;
            indices = savedIndices;
            if(!f.name.empty())
                indices[f.name] = static_cast<std::int32_t>(i + 1);
            path.push_back(static_cast<std::int32_t>(i + 1));
            nextBoundary();
        }
    }
    else
    {
        std::uint32_t index = 0;
        while(!cur.atEnd())
        {
            if(cur.isComma() || cur.isSemicolon())
                fail("empty array element", f.loc);

            ++index;
            path = savedPath;
            indices = savedIndices;
            if(!f.name.empty())
                indices[f.name] = static_cast<std::int32_t>(index);
            path.push_back(static_cast<std::int32_t>(index));

            nextBoundary();

            if(!cur.atEnd() && (cur.isComma() || cur.isSemicolon()))
                cur.consumeDelimiter();
        }
    }

    cur = saved;
    path = savedPath;
    indices = savedIndices;

    // The realized element count pins the count symbol, and a declared count is
    // the same fact from the other side: `count == declared` either confirms it
    // or contradicts. Unnamed arrays get the declared-count check too.
    addEquationTo(journal, countSym,
                  CConstant{Value{static_cast<std::int32_t>(elements.size())}},
                  {}, f.loc);
    if(f.count.valid())
    {
        ScopeId scope = makeScope(fieldId, f.loc);
        SymId declared = pendingSym(f.count, scope, f.loc);
        addEquationTo(journal, countSym, CBinary{BinOp::Add},
                      {declared, constantInt(0, f.loc)}, f.loc);
    }

    if(!elements.empty())
        addEquationTo(journal, end, CBinary{BinOp::Add},
                      {elementStart, constantInt(0, f.loc)}, f.loc);

    return makeSequence(elements, start, end, f.loc);
}

NodeId DataCompoundLayoutBuilder::instantiateSwitch(FieldId,
                                                    const SwitchField& f,
                                                    bool inElement, SymId start,
                                                    SymId end)
{
    const DataItem& item = takeItem(inElement, f.loc);
    if(item.kind != DataItemKind::Case)
        fail("expected a case value", item.loc);

    const SwitchCase* selected = nullptr;
    for(const SwitchCase& c : f.cases)
        if(c.name == item.tag)
        {
            selected = &c;
            break;
        }

    if(!selected)
        fail("unknown switch case " + item.tag, item.loc);

    const std::vector<DataToken>& tokens = inst.data(item.caseBody).tokens;
    Cursor saved = cur;
    cur = Cursor{&tokens, 0};
    NodeId caseNode =
        instantiateFields(selected->fields, false, start, end, selected->loc);
    cur = saved;
    return caseNode;
}

void DataCompoundLayoutBuilder::checkListEnd(bool inElement, yy::location)
{
    if(inElement)
        return;

    cur.skipSeparators();
    if(!cur.atEnd())
        fail("extra value specified", cur.tokens->at(cur.pos).item.loc);
}

std::uint32_t
DataCompoundLayoutBuilder::countSlots(IdList<FieldTag> fields) const
{
    std::uint32_t n = 0;
    for(std::uint32_t i = 0; i < fields.count; ++i)
    {
        const Field& f = inst.field(inst.fieldAt(fields, i));
        if(auto s = std::get_if<SimpleField>(&f))
        {
            if(!s->value.valid())
                ++n;
        }
        else if(std::holds_alternative<ArrayField>(f)
                || std::holds_alternative<SwitchField>(f))
            ++n;
    }
    return n;
}

ExprId DataCompoundLayoutBuilder::resolveNamedValue(ExprId expr, ScopeId scope,
                                                    int depth)
{
    const Scope& s = inst.scopes[scope];
    const Field* field = s.field.valid() ? &inst.field(s.field) : nullptr;
    return ::resolveNamedValue(*inst.program, field, expr, depth);
}

std::vector<ExprId>
DataCompoundLayoutBuilder::compoundComponents(DataId compound, yy::location loc)
{
    std::vector<ExprId> out;
    for(const DataToken& token : inst.data(compound).tokens)
    {
        if(token.kind != DataTokenKind::Item)
            continue;
        if(token.item.kind != DataItemKind::Expr)
            fail("nested compound where a value was expected", token.item.loc);
        out.push_back(token.item.expr);
    }
    if(out.empty())
        fail("empty compound value", std::move(loc));
    return out;
}
