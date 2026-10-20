#include "Core/Decompile.h"

#include <cstdint>
#include <exception>
#include <optional>
#include <sstream>
#include <string>
#include <utility>
#include <variant>

#include "Core/Compile.h"
#include "Core/Eval.h"
#include "Diagnostic.h"

namespace
{

std::int32_t signExtend(std::uint64_t value, unsigned width)
{
    if(width == 0)
        return 0;
    if(width >= 32)
        return static_cast<std::int32_t>(value);

    std::uint32_t mask = (std::uint32_t{1} << width) - 1;
    std::uint32_t result = static_cast<std::uint32_t>(value) & mask;
    if(result & (std::uint32_t{1} << (width - 1)))
        result |= ~mask;
    return static_cast<std::int32_t>(result);
}

class Decoder
{
public:
    explicit Decoder(DeRezContext& ctx)
        : ctx(ctx), services(makeServices()), evaluator(ctx.program, services)
    {}

    bool decode(const TypeDefinition& type, DataCompound& compound)
    {
        return decodeFields(type.fields, compound);
    }

private:
    bool fail(std::string message, yy::location loc);
    EvalServices makeServices();
    std::string matchNamedValue(const SimpleField& field, const Scope& scope,
                                std::uint64_t value, unsigned width) const;
    ExprId addInt(std::int32_t value, yy::location loc);
    ExprId addString(std::string value, yy::location loc);
    ExprId addIdentifier(std::string name, yy::location loc);
    void addValueItem(DataCompound& compound, ExprId expr, yy::location loc);
    void addCompoundItem(DataCompound& compound, DataId data,
                         yy::location loc);
    bool decodeSimple(const SimpleField& field, const Scope& scope,
                      DataCompound& compound);
    bool decodeCompound(const SimpleField& field, DataCompound& compound);
    bool decodeFill(const FillField& field, const Scope& scope);
    bool decodeFields(const FieldRange& fields, DataCompound& compound);

    DeRezContext& ctx;
    EvalServices services;
    ExprEvaluator evaluator;
};

bool Decoder::fail(std::string message, yy::location loc)
{
    if(ctx.error.empty())
    {
        std::ostringstream out;
        // Locations may outlive the lexer's filename string. Do not
        // dereference loc.begin.filename here.
        if(loc.begin.line > 0)
            out << loc.begin.line << ":" << loc.begin.column << ": ";
        out << message;
        ctx.error = out.str();
    }
    return false;
}

EvalServices Decoder::makeServices()
{
    EvalServices result;

    result.label = [this](const std::string& name,
                          const std::vector<std::int32_t>& path)
        -> std::optional<std::int32_t>
    {
        auto it = ctx.labels.find(std::make_pair(name, path));
        if(it == ctx.labels.end())
            return std::nullopt;
        return static_cast<std::int32_t>(it->second);
    };

    result.count = [this](const std::string& name,
                          const std::vector<std::int32_t>& path)
        -> std::optional<std::int32_t>
    {
        auto it = ctx.counts.find(std::make_pair(name, path));
        if(it == ctx.counts.end() || !it->second)
            return std::nullopt;
        return static_cast<std::int32_t>(*it->second);
    };

    result.peek = [this](std::int64_t position, std::int32_t width,
                         const yy::location& loc) -> std::int32_t
    {
        if(position < 0 || width < 0 || width > 32)
            throw EvalError("invalid peek", loc);

        std::uint64_t value = 0;
        if(!ctx.reader.peekBits(static_cast<std::size_t>(position),
                                static_cast<unsigned>(width), value))
            throw EvalError("peek outside the resource", loc);
        return static_cast<std::int32_t>(value);
    };

    return result;
}

std::string Decoder::matchNamedValue(const SimpleField& field,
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
            Value namedValue = evaluator.eval(named.second, scope, 0);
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


ExprId Decoder::addInt(std::int32_t value, yy::location loc)
{
    Expr e;
    e.kind = ExprKind::IntLit;
    e.loc = std::move(loc);
    e.intValue = value;
    return ctx.program.exprs.add(std::move(e));
}

ExprId Decoder::addString(std::string value, yy::location loc)
{
    Expr e;
    e.kind = ExprKind::StringLit;
    e.loc = std::move(loc);
    e.text = std::move(value);
    return ctx.program.exprs.add(std::move(e));
}

ExprId Decoder::addIdentifier(std::string name, yy::location loc)
{
    Expr e;
    e.kind = ExprKind::Identifier;
    e.loc = std::move(loc);
    e.text = std::move(name);
    return ctx.program.exprs.add(std::move(e));
}

void Decoder::addValueItem(DataCompound& compound, ExprId expr,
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

void Decoder::addCompoundItem(DataCompound& compound, DataId data,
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

bool Decoder::decodeSimple(const SimpleField& field, const Scope& scope,
                           DataCompound& compound)
{
    if(field.type == SimpleType::String
       || field.type == SimpleType::PString
       || field.type == SimpleType::WString
       || field.type == SimpleType::CString)
        return fail("string fields are not supported by the Step 3 decoder",
                    field.loc);

    if(field.type == SimpleType::Point || field.type == SimpleType::Rect)
        return decodeCompound(field, compound);

    auto width = fieldWidth(ctx.program, field, scope, &services);
    if(!width)
        return fail("field type is not supported by the Step 3 decoder",
                    field.loc);

    if(field.value.valid())
    {
        if(!ctx.reader.skip(*width))
            return fail("resource is too short for a constant field",
                        field.loc);
        return true;
    }

    std::uint64_t value = 0;
    if(!ctx.reader.readBits(*width, value))
        return fail("resource is too short for a field", field.loc);

    if(field.type == SimpleType::Char)
    {
        std::string text(1, static_cast<char>(value & 0xFF));
        addValueItem(compound, addString(std::move(text), field.loc),
                     field.loc);
        return true;
    }

    std::int32_t decoded;
    if(field.type == SimpleType::Boolean)
        decoded = static_cast<std::int32_t>(value & 1);
    else if(field.type == SimpleType::BitString)
        decoded = static_cast<std::int32_t>(value);
    else
        decoded = signExtend(value, *width);

    std::string name = matchNamedValue(field, scope, value, *width);
    if(!name.empty())
        addValueItem(compound, addIdentifier(std::move(name), field.loc),
                     field.loc);
    else
        addValueItem(compound, addInt(decoded, field.loc), field.loc);
    return true;
}

bool Decoder::decodeCompound(const SimpleField& field, DataCompound& compound)
{
    unsigned count = field.type == SimpleType::Rect ? 4 : 2;
    std::size_t bits = std::size_t(count) * 16;

    if(field.value.valid())
    {
        if(!ctx.reader.skip(bits))
            return fail("resource is too short for a constant field",
                        field.loc);
        return true;
    }

    DataCompound values;
    for(unsigned i = 0; i < count; ++i)
    {
        std::uint64_t value = 0;
        if(!ctx.reader.readBits(16, value))
            return fail("resource is too short for a compound field",
                        field.loc);
        addValueItem(values,
                     addInt(signExtend(value, 16), field.loc),
                     field.loc);
    }

    DataId id = ctx.program.data.add(std::move(values));
    addCompoundItem(compound, id, field.loc);
    return true;
}

bool Decoder::decodeFill(const FillField& field, const Scope& scope)
{
    int unit = static_cast<int>(field.unit);
    if(unit <= 0)
        return fail("invalid fill unit", field.loc);

    if(field.align)
        return ctx.reader.align(static_cast<unsigned>(unit))
                   ? true
                   : fail("resource is too short for alignment", field.loc);

    std::int32_t count = 1;
    if(field.count.valid())
        count = toInt(evaluator.eval(field.count, scope, 0), field.loc);

    if(count < 0)
        return fail("negative fill count", field.loc);

    std::size_t bits = static_cast<std::size_t>(count) * unit;
    if(!ctx.reader.skip(bits))
        return fail("resource is too short for fill", field.loc);
    return true;
}

bool Decoder::decodeFields(const FieldRange& fields, DataCompound& compound)
{
    for(std::uint32_t i = 0; i < fields.count; ++i)
    {
        FieldId id = ctx.program.fieldAt(fields, i);
        const Field& field = ctx.program.field(id);

        Scope scope;
        scope.field = id;
        scope.path = ctx.path;
        scope.indices = ctx.indices;

        if(auto simple = std::get_if<SimpleField>(&field))
        {
            if(!decodeSimple(*simple, scope, compound))
                return false;
        }
        else if(auto label = std::get_if<LabelField>(&field))
        {
            ctx.labels[std::make_pair(label->name, ctx.path)] =
                static_cast<std::int64_t>(ctx.reader.position());
        }
        else if(auto fill = std::get_if<FillField>(&field))
        {
            if(!decodeFill(*fill, scope))
                return false;
        }
        else if(auto array = std::get_if<ArrayField>(&field))
        {
            return fail("array fields are not supported by the decoder "
                        "infrastructure",
                        array->loc);
        }
        else if(auto sw = std::get_if<SwitchField>(&field))
        {
            return fail("switch fields are not supported by the decoder "
                        "infrastructure",
                        sw->loc);
        }
    }
    return true;
}

} // namespace

bool BitReader::readBits(unsigned nBits, std::uint64_t& value)
{
    if(nBits > 64 || nBits > remaining())
        return false;

    std::uint64_t result = 0;
    for(unsigned i = 0; i < nBits; ++i)
    {
        std::size_t bitPosition = position_ + i;
        unsigned byte = static_cast<unsigned char>(data_[bitPosition / 8]);
        unsigned bit = (byte >> (7 - (bitPosition % 8))) & 1u;
        result = (result << 1) | bit;
    }

    value = result;
    position_ += nBits;
    return true;
}

bool BitReader::peekBits(std::size_t position, unsigned nBits,
                         std::uint64_t& value) const
{
    if(nBits > 64 || position > sizeBits() || nBits > sizeBits() - position)
        return false;

    std::uint64_t result = 0;
    for(unsigned i = 0; i < nBits; ++i)
    {
        std::size_t bitPosition = position + i;
        unsigned byte = static_cast<unsigned char>(data_[bitPosition / 8]);
        unsigned bit = (byte >> (7 - (bitPosition % 8))) & 1u;
        result = (result << 1) | bit;
    }

    value = result;
    return true;
}

bool BitReader::readBytes(std::size_t count, std::string& value)
{
    if(count > remaining() / 8)
        return false;

    std::string result(count, '\0');
    for(std::size_t i = 0; i < count; ++i)
    {
        std::uint64_t byte = 0;
        if(!readBits(8, byte))
            return false;
        result[i] = static_cast<char>(byte);
    }

    value = std::move(result);
    return true;
}

bool BitReader::skip(std::size_t nBits)
{
    if(nBits > remaining())
        return false;
    position_ += nBits;
    return true;
}

bool BitReader::align(unsigned unitBits)
{
    if(unitBits == 0)
        return false;

    std::size_t remainder = position_ % unitBits;
    if(remainder == 0)
        return true;
    return skip(unitBits - remainder);
}

DecodeResult decodeResource(Program& program, const TypeDefinition& type,
                            std::string_view data, std::size_t maxBytes)
{
    DecodeResult result;

    if(data.size() > maxBytes)
    {
        result.error = "resource is larger than the configured limit";
        return result;
    }

    DeRezContext ctx(program, data);
    Decoder decoder(ctx);
    DataCompound compound;

    bool decoded = false;
    try
    {
        decoded = decoder.decode(type, compound);
    }
    catch(const std::exception& e)
    {
        result.error = e.what();
        return result;
    }

    if(!decoded)
    {
        result.error = ctx.error.empty() ? "decoder failed" : ctx.error;
        return result;
    }

    if(ctx.reader.remaining() >= 8)
    {
        result.error = "trailing bytes after decoding";
        return result;
    }

    // Resources are byte-granular, so a schema that is not a whole number of
    // bytes leaves zero padding in the final byte.
    if(ctx.reader.remaining() > 0)
    {
        std::uint64_t padding = 0;
        if(!ctx.reader.peekBits(ctx.reader.position(),
                                static_cast<unsigned>(ctx.reader.remaining()),
                                padding)
           || padding != 0)
        {
            result.error = "non-zero padding after decoding";
            return result;
        }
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
