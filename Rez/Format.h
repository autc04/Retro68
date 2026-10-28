#ifndef REZ_FORMAT_H
#define REZ_FORMAT_H

#include <initializer_list>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "Core/Decompile.h"
#include "Core/Id.h"
#include "Core/Model.h"
#include "ResType.h"

class Resource;

struct DocTag;
using DocId = Id<DocTag>;
inline constexpr DocId noDoc{};

enum class DocKind
{
    Empty,
    Text,
    Concat,
    Line,
    SoftLine,
    HardLine,
    Indent,
    Align,
    Group,
    IfBreak
};

struct DocNode
{
    DocKind kind = DocKind::Empty;
    std::string text;
    DocId first = noDoc;
    DocId second = noDoc;
    std::vector<DocId> children;
};

using DocArena = Arena<DocTag, DocNode>;

enum class IndentStyle
{
    Tabs,
    Spaces
};

struct RenderOptions
{
    int maxWidth = 80;
    IndentStyle indentStyle = IndentStyle::Spaces;
    int indentWidth = 4;
    bool finalNewline = true;
};

DocId empty(DocArena& arena);
DocId text(DocArena& arena, std::string value);
DocId line(DocArena& arena);
DocId softline(DocArena& arena);
DocId hardline(DocArena& arena);

DocId concat(DocArena& arena, std::span<const DocId> items);
DocId concat(DocArena& arena, std::initializer_list<DocId> items);
DocId joined(DocArena& arena, DocId separator, std::span<const DocId> items);

// Exactly one indentation level.
DocId indent(DocArena& arena, DocId doc);
// Align line breaks in doc to the current output column.
DocId align(DocArena& arena, DocId doc);
DocId group(DocArena& arena, DocId doc);
DocId ifBreak(DocArena& arena, DocId broken, DocId flat);

std::string render(const DocArena& arena, DocId doc,
                   const RenderOptions& options = RenderOptions());

// Rez value spelling helpers.
std::string formatTypeCode(ResType type);
std::string formatStringLiteral(const std::string& value);
std::string formatAttributes(int attr);

// Canonical data-only statement for a resource.
std::string formatDataResource(const Resource& resource,
                               const RenderOptions& options = RenderOptions());

// Canonical typed statement for a decoded resource body.
std::string formatTypedResource(const Program& program,
                                const TypeDefinition& type,
                                DataId body,
                                const Resource& resource,
                                const RenderOptions& options = RenderOptions());

// Render arbitrary text as Rez comment lines, one `//` per input line.
// Returns an empty string for empty input.
std::string formatCommentBlock(std::string_view text);

// Comment lines explaining why a typed decode fell back to `data`: the error,
// the best-effort decoded resource when one was built, and any round-trip byte
// mismatch. Returns an empty string when the decode succeeded.
std::string formatDecodeComments(const Program& program,
                                 const TypeDefinition& type,
                                 const Resource& resource,
                                 const DecodeResult& result,
                                 const RenderOptions& options = RenderOptions());

#endif // REZ_FORMAT_H
