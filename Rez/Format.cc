#include "Format.h"

#include <algorithm>
#include <cstdint>
#include <iomanip>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string_view>
#include <utility>
#include <vector>

#include "Core/Expr.h"
#include "Diagnostic.h"
#include "ResourceFork.h"

namespace
{

class Renderer
{
public:
    Renderer(const DocArena& arena, const RenderOptions& options)
        : arena(arena), options(options)
    {
    }

    std::string render(DocId doc);

private:
    void renderDoc(DocId id, bool flat, int indentLevel,
                   std::optional<int> alignColumn);
    bool fits(DocId id, int& remaining) const;
    void newline(int indentLevel, std::optional<int> alignColumn);

    const DocArena& arena;
    const RenderOptions& options;
    std::string out;
    int column = 0;
};

std::string Renderer::render(DocId doc)
{
    renderDoc(doc, false, 0, std::nullopt);
    if(options.finalNewline && !out.empty() && out.back() != '\n')
        out.push_back('\n');
    return std::move(out);
}

void Renderer::renderDoc(DocId id, bool flat, int indentLevel,
                         std::optional<int> alignColumn)
{
    if(!id.valid())
        return;

    const DocNode& node = arena[id];
    switch(node.kind)
    {
        case DocKind::Empty:
            break;

        case DocKind::Text:
            out += node.text;
            column += static_cast<int>(node.text.size());
            break;

        case DocKind::Concat:
            for(DocId child : node.children)
                renderDoc(child, flat, indentLevel, alignColumn);
            break;

        case DocKind::Line:
            if(flat)
            {
                out.push_back(' ');
                ++column;
            }
            else
                newline(indentLevel, alignColumn);
            break;

        case DocKind::SoftLine:
            if(!flat)
                newline(indentLevel, alignColumn);
            break;

        case DocKind::HardLine:
            newline(indentLevel, alignColumn);
            break;

        case DocKind::Indent:
            renderDoc(node.first, flat, indentLevel + 1, alignColumn);
            break;

        case DocKind::Align:
            renderDoc(node.first, flat, indentLevel, column);
            break;

        case DocKind::Group:
        {
            int remaining = options.maxWidth - column;
            bool childFlat = fits(node.first, remaining);
            renderDoc(node.first, childFlat, indentLevel, alignColumn);
            break;
        }

        case DocKind::IfBreak:
            renderDoc(flat ? node.second : node.first, flat, indentLevel,
                      alignColumn);
            break;
    }
}

bool Renderer::fits(DocId id, int& remaining) const
{
    if(!id.valid())
        return true;

    const DocNode& node = arena[id];
    switch(node.kind)
    {
        case DocKind::Empty:
            return true;

        case DocKind::Text:
            remaining -= static_cast<int>(node.text.size());
            return remaining >= 0;

        case DocKind::Concat:
            for(DocId child : node.children)
                if(!fits(child, remaining))
                    return false;
            return true;

        case DocKind::Line:
            --remaining;
            return remaining >= 0;

        case DocKind::SoftLine:
            return true;

        case DocKind::HardLine:
            return true;

        case DocKind::Indent:
        case DocKind::Align:
        case DocKind::Group:
            return fits(node.first, remaining);

        case DocKind::IfBreak:
            return fits(node.second, remaining);
    }
    return true;
}

void Renderer::newline(int indentLevel, std::optional<int> alignColumn)
{
    out.push_back('\n');
    column = 0;

    int unit = std::max(1, options.indentWidth);
    if(alignColumn)
    {
        int target = std::max(0, *alignColumn);
        if(options.indentStyle == IndentStyle::Tabs)
        {
            int tabs = target / unit;
            int spaces = target % unit;
            out.append(static_cast<std::size_t>(tabs), '\t');
            out.append(static_cast<std::size_t>(spaces), ' ');
        }
        else
        {
            out.append(static_cast<std::size_t>(target), ' ');
        }
        column = target;
        return;
    }

    if(options.indentStyle == IndentStyle::Tabs)
    {
        out.append(static_cast<std::size_t>(indentLevel), '\t');
        column = indentLevel * unit;
    }
    else
    {
        int spaces = indentLevel * unit;
        out.append(static_cast<std::size_t>(spaces), ' ');
        column = spaces;
    }
}

DocId makeNode(DocArena& arena, DocKind kind)
{
    DocNode node;
    node.kind = kind;
    return arena.add(std::move(node));
}

std::string hexByte(unsigned int value)
{
    static const char digits[] = "0123456789ABCDEF";
    std::string result;
    result.push_back(digits[(value >> 4) & 0xF]);
    result.push_back(digits[value & 0xF]);
    return result;
}

std::string formatHexLine(std::string_view data, std::size_t offset,
                          std::size_t count)
{
    std::string line = "$\"";
    for(std::size_t i = 0; i < count; ++i)
    {
        if(i > 0 && i % 2 == 0)
            line.push_back(' ');
        line += hexByte(static_cast<unsigned char>(data[offset + i]));
    }
    line.push_back('"');
    return line;
}

std::string formatByteWindow(std::string_view bytes)
{
    if(bytes.empty())
        return "(nothing)";

    std::string result;
    for(std::size_t i = 0; i < bytes.size(); ++i)
    {
        if(i > 0)
            result.push_back(' ');
        result += hexByte(static_cast<unsigned char>(bytes[i]));
    }
    return result;
}

// Escape one byte of a Rez string literal.
std::string escapedByte(unsigned char c)
{
    switch(c)
    {
        case '\r': return "\\r";
        case '\n': return "\\n";
        case '\t': return "\\t";
        case '"':  return "\\\"";
        case '\\': return "\\0x5C";
        default:
            if(c >= 0x20 && c <= 0x7E)
                return std::string(1, static_cast<char>(c));
            return "\\0x" + hexByte(c);
    }
}

// Maximum escaped width of one literal.
constexpr std::size_t stringLiteralWidth = 60;

// Split a value into literals of at most stringLiteralWidth escaped columns.
// Rez concatenates adjacent literals, so a split may fall anywhere between
// whole bytes; it never lands inside an escape sequence.
std::vector<DocId> stringLiteralChunks(DocArena& arena,
                                       const std::string& value)
{
    std::vector<DocId> literals;
    std::string chunk;
    std::size_t width = 0;

    auto flush = [&] {
        literals.push_back(text(arena, "\"" + chunk + "\""));
        chunk.clear();
        width = 0;
    };

    for(unsigned char c : value)
    {
        std::string piece = escapedByte(c);
        if(width > 0 && width + piece.size() > stringLiteralWidth)
            flush();
        chunk += piece;
        width += piece.size();
    }
    flush();
    return literals;
}

// A string value as a Rez string expression. Short values are one literal;
// long ones are adjacent literals separated by `line`, so they wrap when the
// enclosing group breaks.
DocId escapedStringDoc(DocArena& arena, const std::string& value)
{
    std::vector<DocId> literals = stringLiteralChunks(arena, value);
    if(literals.size() == 1)
        return literals.front();
    return group(arena, joined(arena, line(arena), literals));
}

// A hex string value: 16 bytes per literal, the same window as a `data`
// statement's hex dump.
DocId hexStringDoc(DocArena& arena, std::string_view data)
{
    std::vector<DocId> literals;
    for(std::size_t offset = 0; offset < data.size(); offset += 16)
        literals.push_back(text(arena, formatHexLine(
            data, offset, std::min<std::size_t>(16, data.size() - offset))));

    if(literals.empty())
        return text(arena, "$\"\"");
    if(literals.size() == 1)
        return literals.front();
    return group(arena, joined(arena, line(arena), literals));
}

// The statement head. A long name wraps onto its own indented lines; a short
// one keeps the whole spec on one line.
DocId resourceSpec(DocArena& arena, const Resource& resource,
                   const char* keyword)
{
    DocId spec = text(arena, std::string(keyword) + " "
                            + formatTypeCode(resource.getType())
                            + " (" + std::to_string(resource.getID()));

    const std::string name = resource.getName();
    if(!name.empty())
        spec = group(arena, concat(arena, {
            spec,
            text(arena, ","),
            indent(arena, concat(arena, {
                line(arena),
                escapedStringDoc(arena, name)
            }))
        }));

    return concat(arena, {
        spec,
        text(arena, formatAttributes(resource.getAttr())),
        text(arena, ") ")
    });
}

std::uint32_t maskBits(unsigned width)
{
    return width >= 32 ? std::uint32_t{0xFFFFFFFFu}
                       : ((std::uint32_t{1} << width) - 1);
}

std::string formatHexValue(std::uint32_t value, unsigned width)
{
    static const char digits[] = "0123456789ABCDEF";
    unsigned count = (width + 3) / 4;

    std::string result = "$";
    for(unsigned i = count; i > 0; --i)
        result.push_back(digits[(value >> ((i - 1) * 4)) & 0xF]);
    return result;
}

std::string formatBinaryValue(std::uint32_t value, unsigned width)
{
    std::string result = "0b";
    for(unsigned i = width; i > 0; --i)
        result.push_back(((value >> (i - 1)) & 1u) ? '1' : '0');
    return result;
}

bool isLiteralText(std::uint32_t value)
{
    for(int i = 3; i >= 0; --i)
    {
        unsigned char c = static_cast<unsigned char>((value >> (i * 8)) & 0xFF);
        if(c < 0x20 || c > 0x7E || c == '\'' || c == '\\')
            return false;
    }
    return true;
}

std::string formatIntegerValue(std::uint8_t attrs,
                               std::int32_t value, unsigned width)
{
    if(width == 0)
        return "0";

    std::uint32_t raw = static_cast<std::uint32_t>(value) & maskBits(width);

    if(attrs & AttrHex)
        return formatHexValue(raw, width);
    if(attrs & AttrBinary)
        return formatBinaryValue(raw, width);
    if((attrs & AttrLiteral) && width == 32 && isLiteralText(raw))
    {
        std::string result = "'";
        for(int i = 3; i >= 0; --i)
            result.push_back(static_cast<char>((raw >> (i * 8)) & 0xFF));
        result.push_back('\'');
        return result;
    }
    if(attrs & AttrUnsigned)
        return std::to_string(raw);
    return std::to_string(value);
}

DocId bracedList(DocArena& arena, const std::vector<DocId>& items)
{
    if(items.empty())
        return concat(arena, {
            text(arena, "{"),
            hardline(arena),
            text(arena, "}")
        });

    DocId inner = joined(arena,
                         concat(arena, { text(arena, ","), line(arena) }),
                         items);
    return group(arena, concat(arena, {
        text(arena, "{"),
        indent(arena, concat(arena, { softline(arena), inner })),
        softline(arena),
        text(arena, "}")
    }));
}

// DeRez's wide display format: the elements of a wide array are separated by a
// comma and space instead of a comma, return, and tab, so the whole list stays
// on one line regardless of the available width.
DocId wideBracedList(DocArena& arena, const std::vector<DocId>& items)
{
    if(items.empty())
        return text(arena, "{}");

    return concat(arena, {
        text(arena, "{"),
        joined(arena, text(arena, ", "), items),
        text(arena, "}")
    });
}

DocId formatSimpleItem(const Program& program, const SimpleField& field,
                       const Scope& scope, const DataItem& item,
                       DocArena& arena)
{
    if(field.type == SimpleType::Char)
    {
        if(item.kind != DataItemKind::Expr)
            throw std::logic_error("expected a char value");
        const Expr& e = program.exprs[item.expr];
        if(e.kind != ExprKind::StringLit)
            throw std::logic_error("expected a char string");
        return text(arena, formatStringLiteral(e.text));
    }

    if(isStringType(field.type))
    {
        if(item.kind != DataItemKind::Expr)
            throw std::logic_error("expected a string value");
        const Expr& e = program.exprs[item.expr];
        if(e.kind != ExprKind::StringLit)
            throw std::logic_error("expected a string literal");
        if(field.attrs & AttrHex)
            return hexStringDoc(arena, e.text);
        return escapedStringDoc(arena, e.text);
    }

    if(field.type == SimpleType::Point || field.type == SimpleType::Rect)
    {
        if(item.kind != DataItemKind::Compound)
            throw std::logic_error("expected a compound value");

        std::vector<DocId> components;
        for(const DataToken& token : program.data[item.compound].tokens)
        {
            if(token.kind != DataTokenKind::Item)
                continue;
            if(token.item.kind != DataItemKind::Expr)
                throw std::logic_error("expected a compound component");
            const Expr& e = program.exprs[token.item.expr];
            if(e.kind != ExprKind::IntLit)
                throw std::logic_error("expected an integer component");
            components.push_back(text(arena, formatIntegerValue(
                field.attrs, e.intValue, 16)));
        }
        return bracedList(arena, components);
    }

    if(item.kind != DataItemKind::Expr)
        throw std::logic_error("expected a scalar value");
    const Expr& e = program.exprs[item.expr];
    if(e.kind == ExprKind::Identifier)
        return text(arena, e.text);
    if(e.kind != ExprKind::IntLit)
        throw std::logic_error("expected an integer value");

    auto width = fieldWidth(program, field, scope);
    if(!width)
        throw std::logic_error("unsupported width in typed resource");
    return text(arena, formatIntegerValue(field.attrs, e.intValue, *width));
}

const DataItem& nextItem(const DataCompound& compound, std::size_t& pos,
                         const char* message)
{
    while(pos < compound.tokens.size()
          && compound.tokens[pos].kind != DataTokenKind::Item)
        ++pos;
    if(pos >= compound.tokens.size())
        throw std::logic_error(message);
    return compound.tokens[pos++].item;
}

DocId formatFieldList(const Program& program, IdList<FieldTag> fields,
                      const DataCompound& compound, DocArena& arena);

// The same walk without the surrounding braces: an array element's values print
// flat, so that a following schema reads them back in order.
std::vector<DocId> formatFieldItems(const Program& program,
                                    IdList<FieldTag> fields,
                                    const DataCompound& compound,
                                    DocArena& arena);

// A selected switch case: the tag from the data item, the body formatted
// against the case's field list.
DocId formatCaseItem(const Program& program, const SwitchField& field,
                     const DataItem& item, DocArena& arena)
{
    if(item.kind != DataItemKind::Case)
        throw std::logic_error("expected a switch case");

    const SwitchCase* selected = nullptr;
    for(const SwitchCase& c : field.cases)
        if(nameEqual(c.name, item.tag))
        {
            selected = &c;
            break;
        }
    if(!selected)
        throw std::logic_error("switch case is not declared by the type");

    DocId body = formatFieldList(program, selected->fields,
                                 program.data[item.caseBody], arena);
    return concat(arena,
                  {text(arena, item.tag), text(arena, " "), body});
}

// An array field's value: a braced group holding the elements' values, flat, in
// order. The data tree terminates every element, so a run of items up to a
// separator is one element. DeRez canonicalises the separators: commas between
// elements, and a lone `;` for a single element that has no values at all,
// because `{}` would be zero elements and `{,}` two.
DocId formatArrayItem(const Program& program, const ArrayField& field,
                      const DataItem& item, DocArena& arena)
{
    if(item.kind != DataItemKind::Compound)
        throw std::logic_error("expected an array value");

    const std::vector<DataToken>& tokens = program.data[item.compound].tokens;

    std::vector<DocId> elements;
    bool hasValues = false;
    DataCompound element;
    for(const DataToken& token : tokens)
    {
        if(token.kind == DataTokenKind::Item)
        {
            hasValues = true;
            element.tokens.push_back(token);
            continue;
        }

        elements.push_back(joined(
            arena, text(arena, ", "),
            formatFieldItems(program, field.fields, element, arena)));
        element.tokens.clear();
    }
    if(!element.tokens.empty())
        elements.push_back(joined(
            arena, text(arena, ", "),
            formatFieldItems(program, field.fields, element, arena)));

    auto braced = [&](const std::vector<DocId>& items)
    {
        return field.wide ? wideBracedList(arena, items)
                          : bracedList(arena, items);
    };

    if(!hasValues)
    {
        if(elements.empty())
            return text(arena, "{}");
        if(elements.size() == 1)
            return text(arena, "{;}");
        std::vector<DocId> empty(elements.size(), text(arena, ""));
        return braced(empty);
    }
    return braced(elements);
}

DocId formatFieldList(const Program& program, IdList<FieldTag> fields,
                      const DataCompound& compound, DocArena& arena)
{
    return bracedList(arena,
                      formatFieldItems(program, fields, compound, arena));
}

std::vector<DocId> formatFieldItems(const Program& program,
                                    IdList<FieldTag> fields,
                                    const DataCompound& compound,
                                    DocArena& arena)
{
    std::size_t pos = 0;
    std::vector<DocId> items;

    for(std::uint32_t i = 0; i < fields.count; ++i)
    {
        FieldId fieldId = program.fieldAt(fields, i);
        const Field& field = program.field(fieldId);
        if(auto simple = std::get_if<SimpleField>(&field))
        {
            if(simple->value.valid())
                continue;
            const DataItem& item = nextItem(
                compound, pos, "typed resource is missing a value");

            Scope scope;
            scope.field = fieldId;
            items.push_back(
                formatSimpleItem(program, *simple, scope, item, arena));
        }
        else if(std::holds_alternative<LabelField>(field)
             || std::holds_alternative<FillField>(field))
        {
            continue;
        }
        else if(auto sw = std::get_if<SwitchField>(&field))
        {
            const DataItem& item = nextItem(
                compound, pos, "typed resource is missing a switch case");
            items.push_back(formatCaseItem(program, *sw, item, arena));
        }
        else if(auto array = std::get_if<ArrayField>(&field))
        {
            const DataItem& item = nextItem(
                compound, pos, "typed resource is missing an array");
            items.push_back(formatArrayItem(program, *array, item, arena));
        }
        else
        {
            throw std::logic_error(
                "typed resource contains an unsupported field");
        }
    }

    while(pos < compound.tokens.size()
          && compound.tokens[pos].kind != DataTokenKind::Item)
        ++pos;
    if(pos != compound.tokens.size())
        throw std::logic_error("typed resource has unused values");

    return items;
}

} // namespace

DocId empty(DocArena& arena)
{
    return makeNode(arena, DocKind::Empty);
}

DocId text(DocArena& arena, std::string value)
{
    DocNode node;
    node.kind = DocKind::Text;
    node.text = std::move(value);
    return arena.add(std::move(node));
}

DocId line(DocArena& arena)
{
    return makeNode(arena, DocKind::Line);
}

DocId softline(DocArena& arena)
{
    return makeNode(arena, DocKind::SoftLine);
}

DocId hardline(DocArena& arena)
{
    return makeNode(arena, DocKind::HardLine);
}

DocId concat(DocArena& arena, std::span<const DocId> items)
{
    DocNode node;
    node.kind = DocKind::Concat;
    node.children.assign(items.begin(), items.end());
    return arena.add(std::move(node));
}

DocId concat(DocArena& arena, std::initializer_list<DocId> items)
{
    DocNode node;
    node.kind = DocKind::Concat;
    node.children.assign(items.begin(), items.end());
    return arena.add(std::move(node));
}

DocId joined(DocArena& arena, DocId separator, std::span<const DocId> items)
{
    if(items.empty())
        return empty(arena);

    DocId result = items.front();
    for(std::size_t i = 1; i < items.size(); ++i)
        result = concat(arena, {result, separator, items[i]});
    return result;
}

DocId indent(DocArena& arena, DocId doc)
{
    DocNode node;
    node.kind = DocKind::Indent;
    node.first = doc;
    return arena.add(std::move(node));
}

DocId align(DocArena& arena, DocId doc)
{
    DocNode node;
    node.kind = DocKind::Align;
    node.first = doc;
    return arena.add(std::move(node));
}

DocId group(DocArena& arena, DocId doc)
{
    DocNode node;
    node.kind = DocKind::Group;
    node.first = doc;
    return arena.add(std::move(node));
}

DocId ifBreak(DocArena& arena, DocId broken, DocId flat)
{
    DocNode node;
    node.kind = DocKind::IfBreak;
    node.first = broken;
    node.second = flat;
    return arena.add(std::move(node));
}

std::string render(const DocArena& arena, DocId doc,
                   const RenderOptions& options)
{
    Renderer renderer(arena, options);
    return renderer.render(doc);
}

std::string formatTypeCode(ResType type)
{
    unsigned int value = static_cast<unsigned int>(static_cast<int>(type));
    unsigned char bytes[4] = {
        static_cast<unsigned char>(value >> 24),
        static_cast<unsigned char>(value >> 16),
        static_cast<unsigned char>(value >> 8),
        static_cast<unsigned char>(value)
    };

    bool printable = true;
    for(unsigned char c : bytes)
        if(c < 0x20 || c > 0x7E || c == '\'' || c == '\\')
            printable = false;

    if(printable)
    {
        std::string result = "'";
        for(unsigned char c : bytes)
            result.push_back(static_cast<char>(c));
        result.push_back('\'');
        return result;
    }

    std::ostringstream out;
    out << "0x" << std::hex << std::uppercase
        << std::setw(8) << std::setfill('0') << value;
    return out.str();
}

std::string formatStringLiteral(const std::string& value)
{
    std::string result = "\"";
    for(unsigned char c : value)
        result += escapedByte(c);
    result.push_back('"');
    return result;
}

std::string formatAttributes(int attr)
{
    struct AttributeName
    {
        int bit;
        const char *name;
    };
    static const AttributeName attributeNames[] = {
        { 0x40, "sysheap" },
        { 0x20, "purgeable" },
        { 0x10, "locked" },
        { 0x08, "protected" },
        { 0x04, "preload" },
        { 0x02, "changed" },
    };

    attr &= 0xFF;
    std::string result;
    int namedBits = 0;
    for(const AttributeName& attribute : attributeNames)
    {
        if(attr & attribute.bit)
        {
            result += ", ";
            result += attribute.name;
            namedBits |= attribute.bit;
        }
    }

    int remaining = attr & ~namedBits;
    if(remaining != 0)
        result += ", 0x" + hexByte(static_cast<unsigned int>(remaining));

    return result;
}

std::string formatDataResource(const Resource& resource,
                               const RenderOptions& options)
{
    DocArena arena;
    const std::string& data = resource.getData();
    DocId body;
    if(data.empty())
    {
        body = concat(arena, {
            text(arena, "{"),
            hardline(arena),
            text(arena, "}")
        });
    }
    else
    {
        std::vector<DocId> lines;
        for(std::size_t offset = 0; offset < data.size(); offset += 16)
        {
            std::size_t count = std::min<std::size_t>(16, data.size() - offset);
            lines.push_back(text(arena, formatHexLine(data, offset, count)));
        }

        DocId linesDoc = joined(arena, hardline(arena), lines);
        DocId indented = indent(arena, concat(arena, {
            hardline(arena),
            linesDoc
        }));
        body = concat(arena, {
            text(arena, "{"),
            indented,
            hardline(arena),
            text(arena, "}")
        });
    }

    DocId statement = concat(arena, {
        resourceSpec(arena, resource, "data"),
        body,
        text(arena, ";")
    });
    return render(arena, statement, options);
}

std::string formatTypedResource(const Program& program,
                                const TypeDefinition& type,
                                DataId body,
                                const Resource& resource,
                                const RenderOptions& options)
{
    DocArena arena;
    DocId fields = formatFieldList(program, type.fields, program.data[body],
                                   arena);

    DocId statement = concat(arena, {
        resourceSpec(arena, resource, "resource"),
        fields,
        text(arena, ";")
    });
    return render(arena, statement, options);
}

std::string formatCommentBlock(std::string_view text)
{
    std::string result;
    std::size_t begin = 0;
    while(begin < text.size())
    {
        std::size_t end = text.find('\n', begin);
        if(end == std::string_view::npos)
            end = text.size();

        std::string_view line = text.substr(begin, end - begin);
        if(!line.empty() && line.back() == '\r')
            line.remove_suffix(1);

        result += "//";
        if(!line.empty())
        {
            result += ' ';
            result += line;
        }
        result += '\n';

        begin = end + 1;
    }
    return result;
}

std::string formatDecodeComments(const Program& program,
                                 const TypeDefinition& type,
                                 const Resource& resource,
                                 const DecodeResult& result,
                                 const RenderOptions& options)
{
    if(result.ok)
        return "";

    std::string text = "DeRez: ";
    const std::string location = formatLocation(result.location);
    if(!location.empty())
        text += location + ": ";
    text += result.error.empty() ? "the resource could not be decoded"
                                 : result.error;
    text += "; using data\n";

    if(result.body.valid())
    {
        text += "decoded resource:\n";
        try
        {
            std::string typed = formatTypedResource(program, type, result.body,
                                                    resource, options);
            while(!typed.empty() && typed.back() == '\n')
                typed.pop_back();
            text += typed;
            text += '\n';
        }
        catch(const std::exception& e)
        {
            text += "could not render the decoded resource: ";
            text += e.what();
            text += '\n';
        }
    }

    if(result.mismatch)
    {
        const DecodeMismatch& mismatch = *result.mismatch;
        text += "round-trip mismatch at byte "
              + std::to_string(mismatch.offset) + ", bit "
              + std::to_string(mismatch.bit)
              + " (bit 0 is the most significant)\n";
        text += "  input:      " + std::to_string(mismatch.actualSize)
              + " bytes: " + formatByteWindow(mismatch.actual) + '\n';
        text += "  recompiled: " + std::to_string(mismatch.expectedSize)
              + " bytes: " + formatByteWindow(mismatch.expected) + '\n';
    }

    return formatCommentBlock(text);
}
