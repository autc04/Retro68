#include "Format.h"

#include <algorithm>
#include <cstdint>
#include <iomanip>
#include <optional>
#include <sstream>
#include <string_view>
#include <utility>
#include <vector>

#include "ResourceFork.h"

namespace rez
{
namespace
{

class Renderer
{
public:
    Renderer(const DocArena& arena, const RenderOptions& options)
        : arena(arena), options(options)
    {
    }

    std::string render(DocId doc)
    {
        renderDoc(doc, false, 0, std::nullopt);
        if(options.finalNewline && !out.empty() && out.back() != '\n')
            out.push_back('\n');
        return std::move(out);
    }

private:
    void renderDoc(DocId id, bool flat, int indentLevel,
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

    bool fits(DocId id, int& remaining) const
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

    void newline(int indentLevel, std::optional<int> alignColumn)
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

    const DocArena& arena;
    const RenderOptions& options;
    std::string out;
    int column = 0;
};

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

std::string formatHexLine(const std::string& data, std::size_t offset,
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
    {
        switch(c)
        {
            case '\r': result += "\\r"; break;
            case '\n': result += "\\n"; break;
            case '\t': result += "\\t"; break;
            case '"':  result += "\\\""; break;
            case '\\': result += "\\0x5C"; break;
            default:
                if(c >= 0x20 && c <= 0x7E)
                    result.push_back(static_cast<char>(c));
                else
                    result += "\\0x" + hexByte(c);
                break;
        }
    }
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
    std::string spec = "data " + formatTypeCode(resource.getType())
                     + " (" + std::to_string(resource.getID());

    const std::string name = resource.getName();
    if(!name.empty())
        spec += ", " + formatStringLiteral(name);

    spec += formatAttributes(resource.getAttr());
    spec += ") ";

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
        text(arena, spec),
        body,
        text(arena, ";")
    });
    return render(arena, statement, options);
}

} // namespace rez
