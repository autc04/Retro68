#include "Core/Decompile.h"

#include <cstdint>
#include <optional>
#include <sstream>
#include <string>
#include <utility>
#include <variant>

#include "Core/Compile.h"
#include "Diagnostic.h"

namespace
{

std::optional<std::int32_t> constantBinary(BinOp op, std::int32_t a,
                                           std::int32_t b)
{
    std::uint32_t ua = static_cast<std::uint32_t>(a);
    std::uint32_t ub = static_cast<std::uint32_t>(b);

    switch(op)
    {
        case BinOp::Xor: return static_cast<std::int32_t>(ua ^ ub);
        case BinOp::Or:  return static_cast<std::int32_t>(ua | ub);
        case BinOp::And: return static_cast<std::int32_t>(ua & ub);
        case BinOp::Shl:
            if(b < 0 || b > 31)
                return std::nullopt;
            return static_cast<std::int32_t>(ua << b);
        case BinOp::Shr:
            if(b < 0 || b > 31)
                return std::nullopt;
            return static_cast<std::int32_t>(ua >> b);
        case BinOp::Eq:  return a == b ? 1 : 0;
        case BinOp::Ne:  return a != b ? 1 : 0;
        case BinOp::Lt:  return a < b ? 1 : 0;
        case BinOp::Le:  return a <= b ? 1 : 0;
        case BinOp::Gt:  return a > b ? 1 : 0;
        case BinOp::Ge:  return a >= b ? 1 : 0;
        case BinOp::Add: return static_cast<std::int32_t>(ua + ub);
        case BinOp::Sub: return static_cast<std::int32_t>(ua - ub);
        case BinOp::Mul: return static_cast<std::int32_t>(ua * ub);
        case BinOp::Div:
            if(b == 0)
                return std::nullopt;
            return static_cast<std::int32_t>(a / b);
        case BinOp::Mod:
            if(b == 0)
                return std::nullopt;
            return static_cast<std::int32_t>(a % b);
        case BinOp::Concat:
            return std::nullopt;
    }
    return std::nullopt;
}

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
    explicit Decoder(DeRezContext& ctx) : ctx(ctx) {}

    bool decode(const TypeDefinition& type, DataCompound& compound)
    {
        return decodeFields(type.fields, compound);
    }

private:
    bool fail(std::string message, yy::location loc);
    std::optional<std::int32_t> constantInt(ExprId id, int depth = 0) const;
    std::optional<std::int32_t> namedValueInt(const SimpleField& field, ExprId id,
                                              int depth = 0) const;
    std::optional<unsigned> fieldWidth(const SimpleField& field) const;
    std::string matchNamedValue(const SimpleField& field, std::uint64_t value,
                                unsigned width) const;
    ExprId addInt(std::int32_t value, yy::location loc);
    ExprId addString(std::string value, yy::location loc);
    ExprId addIdentifier(std::string name, yy::location loc);
    void addValueItem(DataCompound& compound, ExprId expr, yy::location loc);
    void addCompoundItem(DataCompound& compound, DataId data,
                         yy::location loc);
    bool decodeSimple(const SimpleField& field, DataCompound& compound);
    bool decodeCompound(const SimpleField& field, DataCompound& compound);
    bool decodeFill(const FillField& field);
    bool decodeFields(const FieldRange& fields, DataCompound& compound);

    DeRezContext& ctx;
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

std::optional<std::int32_t> Decoder::constantInt(ExprId id, int depth) const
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

std::optional<std::int32_t> Decoder::namedValueInt(const SimpleField& field,
                                                   ExprId id, int depth) const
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
            auto value = namedValueInt(field, e.args[0], depth + 1);
            if(!value)
                return std::nullopt;
            if(e.unOp == UnOp::Neg)
                return static_cast<std::int32_t>(
                    -static_cast<std::uint32_t>(*value));
            return static_cast<std::int32_t>(
                ~static_cast<std::uint32_t>(*value));
        }

        case ExprKind::Binary:
        {
            auto a = namedValueInt(field, e.args[0], depth + 1);
            auto b = namedValueInt(field, e.args[1], depth + 1);
            if(!a || !b)
                return std::nullopt;
            return constantBinary(e.binOp, *a, *b);
        }

        case ExprKind::Identifier:
        {
            if(!e.args.empty())
                return std::nullopt;
            for(const auto& named : field.namedValues)
                if(named.first == e.text)
                    return namedValueInt(field, named.second, depth + 1);
            return std::nullopt;
        }

        default:
            return std::nullopt;
    }
}

std::string Decoder::matchNamedValue(const SimpleField& field,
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
        auto namedValue = namedValueInt(field, named.second, 0);
        if(namedValue
           && (static_cast<std::uint32_t>(*namedValue) & mask) == bits)
            return named.first;
    }
    return {};
}

std::optional<unsigned> Decoder::fieldWidth(const SimpleField& field) const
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
            // The expression core represents values as 32-bit integers.
            auto width = constantInt(field.width);
            if(!width || *width < 0 || *width > 32)
                return std::nullopt;
            return static_cast<unsigned>(*width);
        }
        default:
            return std::nullopt;
    }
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

bool Decoder::decodeSimple(const SimpleField& field, DataCompound& compound)
{
    if(field.type == SimpleType::String
       || field.type == SimpleType::PString
       || field.type == SimpleType::WString
       || field.type == SimpleType::CString)
        return fail("string fields are not supported by the Step 3 decoder",
                    field.loc);

    if(field.type == SimpleType::Point || field.type == SimpleType::Rect)
        return decodeCompound(field, compound);

    auto width = fieldWidth(field);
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

    std::string name = matchNamedValue(field, value, *width);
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

bool Decoder::decodeFill(const FillField& field)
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

bool Decoder::decodeFields(const FieldRange& fields, DataCompound& compound)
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
