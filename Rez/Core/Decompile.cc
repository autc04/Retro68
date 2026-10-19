#include "Core/Decompile.h"

#include <cstdint>
#include <optional>
#include <sstream>
#include <string>
#include <utility>
#include <variant>

#include "Core/Compile.h"
#include "Diagnostic.h"

namespace rez
{
namespace
{

class Decoder
{
public:
    explicit Decoder(DeRezContext& ctx) : ctx(ctx) {}

    bool decode(const TypeDefinition& type, DataCompound& compound)
    {
        return decodeFields(type.fields, compound);
    }

private:
    bool fail(std::string message, yy::location loc)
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

    std::optional<std::int32_t> constantInt(ExprId id, int depth = 0) const
    {
        if(!id.valid() || depth > 64)
            return std::nullopt;

        const Expr& e = ctx.program.exprs[id];
        switch(e.kind)
        {
            case ExprKind::IntLit:
                return e.intValue;

            case ExprKind::Unary:
            {
                auto value = constantInt(e.args[0], depth + 1);
                if(!value)
                    return std::nullopt;
                if(e.unOp == UnOp::Neg)
                    return static_cast<std::int32_t>(
                        -static_cast<std::uint32_t>(*value));
                return static_cast<std::int32_t>(
                    ~static_cast<std::uint32_t>(*value));
            }

            default:
                return std::nullopt;
        }
    }

    std::optional<unsigned> fieldWidth(const SimpleField& field) const
    {
        switch(field.type)
        {
            case SimpleType::Boolean: return 1;
            case SimpleType::Byte:    return 8;
            case SimpleType::Char:    return 8;
            case SimpleType::Integer: return 16;
            case SimpleType::LongInt: return 32;
            case SimpleType::BitString:
            {
                if(!field.width.valid())
                    return std::nullopt;
                auto width = constantInt(field.width);
                if(!width || *width < 0 || *width > 64)
                    return std::nullopt;
                return static_cast<unsigned>(*width);
            }
            default:
                return std::nullopt;
        }
    }

    ExprId addInt(std::int32_t value, yy::location loc)
    {
        Expr e;
        e.kind = ExprKind::IntLit;
        e.loc = std::move(loc);
        e.intValue = value;
        return ctx.program.exprs.add(std::move(e));
    }

    ExprId addString(std::string value, yy::location loc)
    {
        Expr e;
        e.kind = ExprKind::StringLit;
        e.loc = std::move(loc);
        e.text = std::move(value);
        return ctx.program.exprs.add(std::move(e));
    }

    void addValueItem(DataCompound& compound, ExprId expr, yy::location loc)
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

    bool decodeSimple(const SimpleField& field, DataCompound& compound)
    {
        bool stringOrCompound = field.type == SimpleType::String
                             || field.type == SimpleType::PString
                             || field.type == SimpleType::WString
                             || field.type == SimpleType::CString
                             || field.type == SimpleType::Point
                             || field.type == SimpleType::Rect;
        if(stringOrCompound)
            return fail("string and compound fields are not supported by the "
                        "decoder infrastructure",
                        field.loc);

        auto width = fieldWidth(field);
        if(!width)
            return fail("field type is not supported by the decoder infrastructure",
                        field.loc);

        bool constant = field.value.valid();

        if(constant)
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
        }
        else
        {
            addValueItem(compound,
                         addInt(static_cast<std::int32_t>(value), field.loc),
                         field.loc);
        }
        return true;
    }

    bool decodeFill(const FillField& field)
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
        {
            auto value = constantInt(field.count);
            if(!value)
                return fail("fill count is not a constant expression", field.loc);
            count = *value;
        }

        if(count < 0)
            return fail("negative fill count", field.loc);

        std::size_t bits = static_cast<std::size_t>(count) * unit;
        if(!ctx.reader.skip(bits))
            return fail("resource is too short for fill", field.loc);
        return true;
    }

    bool decodeFields(const FieldRange& fields, DataCompound& compound)
    {
        for(std::uint32_t i = 0; i < fields.count; ++i)
        {
            FieldId id = ctx.program.fieldAt(fields, i);
            const Field& field = ctx.program.field(id);

            if(auto simple = std::get_if<SimpleField>(&field))
            {
                if(!decodeSimple(*simple, compound))
                    return false;
            }
            else if(auto label = std::get_if<LabelField>(&field))
            {
                ctx.labels[std::make_pair(label->name, ctx.path)] =
                    static_cast<std::int64_t>(ctx.reader.position());
            }
            else if(auto fill = std::get_if<FillField>(&field))
            {
                if(!decodeFill(*fill))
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

    DeRezContext& ctx;
};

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

    if(!decoder.decode(type, compound))
    {
        result.error = ctx.error.empty() ? "decoder failed" : ctx.error;
        return result;
    }

    if(ctx.reader.remaining() != 0)
    {
        result.error = "trailing bytes after decoding";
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

} // namespace rez
