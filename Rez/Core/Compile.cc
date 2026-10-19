#include "Core/Compile.h"

#include "Core/Model.h"

#include <algorithm>
#include <cassert>
#include <cctype>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <limits>
#include <map>
#include <optional>
#include <sstream>
#include <string>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace rez
{
namespace
{

// ---------------------------------------------------------------------------
// Bit output
// ---------------------------------------------------------------------------

class BitWriter
{
public:
    void writeBits(std::uint64_t value, unsigned nBits)
    {
        if(nBits == 0)
            return;
        if(nBits > 64)
            throw std::logic_error("bit field wider than 64 bits");

        for(unsigned i = 0; i < nBits; ++i)
        {
            bool bit = ((value >> (nBits - 1 - i)) & 1u) != 0;
            if(bits_ % 8 == 0)
                bytes_.push_back(bit ? 0x80 : 0x00);
            else if(bit)
                bytes_.back() |= static_cast<std::uint8_t>(0x80u >> (bits_ % 8));
            ++bits_;
        }
    }

    void writeZeroBits(std::size_t nBits)
    {
        // Fast path for whole bytes.
        while(nBits >= 8 && bits_ % 8 == 0)
        {
            bytes_.push_back(0);
            bits_ += 8;
            nBits -= 8;
        }
        while(nBits > 0)
        {
            unsigned chunk = static_cast<unsigned>(std::min<std::size_t>(nBits, 64));
            writeBits(0, chunk);
            nBits -= chunk;
        }
    }

    bool read(std::size_t pos, unsigned nBits, std::uint64_t& out) const
    {
        if(nBits > 64 || pos + nBits > bits_)
            return false;

        std::uint64_t value = 0;
        for(unsigned i = 0; i < nBits; ++i)
        {
            std::size_t p = pos + i;
            unsigned b = (bytes_[p / 8] >> (7 - (p % 8))) & 1u;
            value = (value << 1) | b;
        }
        out = value;
        return true;
    }

    std::size_t sizeBits() const { return bits_; }
    std::string data() const { return std::string(bytes_.begin(), bytes_.end()); }

private:
    std::vector<std::uint8_t> bytes_;
    std::size_t bits_ = 0;
};

// ---------------------------------------------------------------------------
// Shared error/diagnostic state
// ---------------------------------------------------------------------------

struct CycleError : EvalError
{
    CycleError(std::string message, yy::location loc,
               std::vector<SymId> cycleSyms)
        : EvalError(std::move(message), std::move(loc)),
          cycle(std::move(cycleSyms))
    {}

    std::vector<SymId> cycle;
};

struct Context
{
    explicit Context(DiagnosticSink sink) : sink(std::move(sink)) {}

    void error(std::string message, yy::location loc)
    {
        hadError = true;
        sink(Diagnostic(Diagnostic::error, std::move(message), std::move(loc)));
    }

    DiagnosticSink sink;
    bool hadError = false;
};

[[noreturn]] void fail(std::string message, yy::location loc)
{
    throw EvalError(std::move(message), std::move(loc));
}

std::int32_t toInt(const Value& v, yy::location loc)
{
    if(!isInt(v))
        fail("expected an integer", std::move(loc));
    return asInt(v);
}

const std::string& toString(const Value& v, yy::location loc)
{
    if(!isString(v))
        fail("expected a string", std::move(loc));
    return asString(v);
}

// ---------------------------------------------------------------------------
// Schema/data conversion from the legacy AST
// ---------------------------------------------------------------------------

SimpleType convertSimpleType(::SimpleField::Type t)
{
    switch(t)
    {
        case ::SimpleField::Type::boolean:   return SimpleType::Boolean;
        case ::SimpleField::Type::byte:      return SimpleType::Byte;
        case ::SimpleField::Type::integer:   return SimpleType::Integer;
        case ::SimpleField::Type::longint:   return SimpleType::LongInt;
        case ::SimpleField::Type::rect:      return SimpleType::Rect;
        case ::SimpleField::Type::point:     return SimpleType::Point;
        case ::SimpleField::Type::char_:     return SimpleType::Char;
        case ::SimpleField::Type::pstring:   return SimpleType::PString;
        case ::SimpleField::Type::wstring:   return SimpleType::WString;
        case ::SimpleField::Type::string:    return SimpleType::String;
        case ::SimpleField::Type::bitstring: return SimpleType::BitString;
    }
    return SimpleType::Integer;
}

BinOp convertBinOp(BinaryOp op)
{
    switch(op)
    {
        case BinaryOp::XOR:        return BinOp::Xor;
        case BinaryOp::OR:         return BinOp::Or;
        case BinaryOp::AND:        return BinOp::And;
        case BinaryOp::SHIFTLEFT:  return BinOp::Shl;
        case BinaryOp::SHIFTRIGHT: return BinOp::Shr;
        case BinaryOp::EQUAL:      return BinOp::Eq;
        case BinaryOp::NOTEQUAL:   return BinOp::Ne;
        case BinaryOp::PLUS:       return BinOp::Add;
        case BinaryOp::MINUS:      return BinOp::Sub;
        case BinaryOp::MULTIPLY:   return BinOp::Mul;
        case BinaryOp::DIVIDE:     return BinOp::Div;
        case BinaryOp::CONCAT:     return BinOp::Concat;
    }
    return BinOp::Add;
}

UnOp convertUnOp(UnaryOp op)
{
    switch(op)
    {
        case UnaryOp::MINUS:      return UnOp::Neg;
        case UnaryOp::COMPLEMENT: return UnOp::Complement;
    }
    return UnOp::Neg;
}

// ---------------------------------------------------------------------------
// Compiler: conversion + instantiation
// ---------------------------------------------------------------------------

struct Cursor
{
    const std::vector<DataToken>* tokens = nullptr;
    std::size_t pos = 0;

    bool atEnd() const { return !tokens || pos >= tokens->size(); }
    bool isComma() const { return !atEnd() && (*tokens)[pos].kind == DataTokenKind::Comma; }
    bool isSemicolon() const { return !atEnd() && (*tokens)[pos].kind == DataTokenKind::Semicolon; }

    void skipSeparators()
    {
        while(!atEnd() && ((*tokens)[pos].kind == DataTokenKind::Comma
                        || (*tokens)[pos].kind == DataTokenKind::Semicolon))
            ++pos;
    }

    const DataItem& takeItem(yy::location loc)
    {
        skipSeparators();
        if(atEnd())
            fail("not enough values specified", std::move(loc));
        return (*tokens)[pos++].item;
    }

    const DataItem& takeItemInElement(yy::location loc)
    {
        while(isComma())
            ++pos;
        if(atEnd() || isSemicolon())
            fail("not enough values specified", std::move(loc));
        return (*tokens)[pos++].item;
    }

    void consumeDelimiter()
    {
        if(!atEnd() && (isComma() || isSemicolon()))
            ++pos;
    }
};

class Compiler
{
public:
    Compiler(ResourceInstance& inst, Context& ctx)
        : inst(inst), ctx(ctx)
    {}

    // --- conversion ---

    ExprId convertExpr(const ExprPtr& expr)
    {
        if(!expr)
            fail("missing expression", yy::location());

        if(auto e = std::dynamic_pointer_cast<IntExpr>(expr))
        {
            Expr out;
            out.kind = ExprKind::IntLit;
            out.loc = e->location;
            out.intValue = e->getValue();
            return inst.exprs.add(std::move(out));
        }

        if(auto e = std::dynamic_pointer_cast<StringExpr>(expr))
        {
            Expr out;
            out.kind = ExprKind::StringLit;
            out.loc = e->location;
            out.text = e->getValue();
            return inst.exprs.add(std::move(out));
        }

        if(auto e = std::dynamic_pointer_cast<CompoundExpr>(expr))
        {
            Expr out;
            out.kind = ExprKind::Compound;
            out.loc = e->location;
            for(const auto& token : e->getTokens())
            {
                if(!token.item)
                    continue;
                if(std::dynamic_pointer_cast<CaseExpr>(token.item))
                    fail("case value used as an expression", token.item->location);
                out.args.push_back(convertExpr(token.item));
            }
            return inst.exprs.add(std::move(out));
        }

        if(auto e = std::dynamic_pointer_cast<BinaryExpr>(expr))
        {
            Expr out;
            out.kind = ExprKind::Binary;
            out.loc = e->location;
            out.binOp = convertBinOp(e->getOp());
            out.args.push_back(convertExpr(e->getLHS()));
            out.args.push_back(convertExpr(e->getRHS()));
            return inst.exprs.add(std::move(out));
        }

        if(auto e = std::dynamic_pointer_cast<UnaryExpr>(expr))
        {
            Expr out;
            out.kind = ExprKind::Unary;
            out.loc = e->location;
            out.unOp = convertUnOp(e->getOp());
            out.args.push_back(convertExpr(e->getOperand()));
            return inst.exprs.add(std::move(out));
        }

        if(auto e = std::dynamic_pointer_cast<IdentifierExpr>(expr))
        {
            Expr out;
            out.kind = ExprKind::Identifier;
            out.loc = e->location;
            out.text = e->id;
            for(const auto& arg : e->arguments)
                out.args.push_back(convertExpr(arg));
            return inst.exprs.add(std::move(out));
        }

        if(auto e = std::dynamic_pointer_cast<CountOfExpr>(expr))
        {
            Expr out;
            out.kind = ExprKind::CountOf;
            out.loc = e->location;
            out.text = e->getArgument()->id;
            for(const auto& arg : e->getArgument()->arguments)
                out.args.push_back(convertExpr(arg));
            return inst.exprs.add(std::move(out));
        }

        if(auto e = std::dynamic_pointer_cast<ArrayIndexExpr>(expr))
        {
            Expr out;
            out.kind = ExprKind::ArrayIndex;
            out.loc = e->location;
            out.text = e->getArgument()->id;
            for(const auto& arg : e->getArgument()->arguments)
                out.args.push_back(convertExpr(arg));
            return inst.exprs.add(std::move(out));
        }

        if(auto e = std::dynamic_pointer_cast<ReadExpr>(expr))
        {
            Expr out;
            out.kind = ExprKind::ReadFile;
            out.loc = e->location;
            out.args.push_back(convertExpr(e->getArgument()));
            return inst.exprs.add(std::move(out));
        }

        if(auto e = std::dynamic_pointer_cast<PeekExpr>(expr))
        {
            Expr out;
            out.kind = ExprKind::Peek;
            out.loc = e->location;
            out.args.push_back(convertExpr(e->getAddress()));
            out.args.push_back(convertExpr(e->getOffset()));
            out.args.push_back(convertExpr(e->getSize()));
            return inst.exprs.add(std::move(out));
        }

        if(auto e = std::dynamic_pointer_cast<UnimplementedExpr>(expr))
            fail(e->getMessage(), e->location);

        fail("unsupported expression", expr->location);
    }

    DataId convertCompound(const CompoundExprPtr& compound)
    {
        DataCompound out;
        if(compound)
        {
            for(const auto& token : compound->getTokens())
            {
                if(!token.item)
                {
                    DataToken t;
                    t.kind = token.delimiter == CompoundExpr::Delimiter::comma
                                ? DataTokenKind::Comma
                                : DataTokenKind::Semicolon;
                    out.tokens.push_back(std::move(t));
                    continue;
                }

                DataItem item;
                item.loc = token.item->location;

                if(auto c = std::dynamic_pointer_cast<CaseExpr>(token.item))
                {
                    item.kind = DataItemKind::Case;
                    item.tag = c->getTag();
                    item.caseBody = convertCompound(c->getBody());
                }
                else if(auto nested = std::dynamic_pointer_cast<CompoundExpr>(token.item))
                {
                    item.kind = DataItemKind::Compound;
                    item.compound = convertCompound(nested);
                }
                else
                {
                    item.kind = DataItemKind::Expr;
                    item.expr = convertExpr(token.item);
                }

                DataToken t;
                t.kind = DataTokenKind::Item;
                t.item = std::move(item);
                out.tokens.push_back(std::move(t));
            }
        }
        return inst.data.add(std::move(out));
    }

    std::vector<FieldId> convertFields(const std::vector<FieldPtr>& fields)
    {
        std::vector<FieldId> out;
        out.reserve(fields.size());
        for(const auto& field : fields)
            out.push_back(convertField(field));
        return out;
    }

    FieldId convertField(const FieldPtr& field)
    {
        if(auto f = std::dynamic_pointer_cast<::SimpleField>(field))
        {
            SimpleField out;
            out.type = convertSimpleType(f->type);
            out.attrs = static_cast<std::uint8_t>(static_cast<int>(f->attrs));
            out.loc = f->location;
            if(f->arrayCount)
                out.width = convertExpr(f->arrayCount);
            if(f->value)
                out.value = convertExpr(f->value);
            for(const auto& named : f->namedValues)
                out.namedValues.emplace_back(named.first, convertExpr(named.second));
            return inst.fields.add(std::move(out));
        }

        if(auto f = std::dynamic_pointer_cast<::ArrayField>(field))
        {
            ArrayField out;
            out.name = f->getName();
            if(f->getCount())
                out.count = convertExpr(f->getCount());
            out.fields = convertFields(f->getFields());
            out.loc = f->location;
            return inst.fields.add(std::move(out));
        }

        if(auto f = std::dynamic_pointer_cast<::SwitchField>(field))
        {
            SwitchField out;
            out.loc = f->location;
            for(const auto& c : f->getCases())
            {
                SwitchCase sc;
                sc.name = c.first;
                sc.fields = convertFields(c.second->getFields());
                sc.loc = c.second->location;
                out.cases.push_back(std::move(sc));
            }
            return inst.fields.add(std::move(out));
        }

        if(auto f = std::dynamic_pointer_cast<::LabelField>(field))
        {
            LabelField out;
            out.name = f->getName();
            out.loc = f->location;
            return inst.fields.add(std::move(out));
        }

        if(auto f = std::dynamic_pointer_cast<::FillAlignField>(field))
        {
            FillField out;
            switch(f->getType())
            {
                case ::FillAlignField::Type::bit:    out.unit = FillUnit::Bit; break;
                case ::FillAlignField::Type::nibble: out.unit = FillUnit::Nibble; break;
                case ::FillAlignField::Type::byte:   out.unit = FillUnit::Byte; break;
                case ::FillAlignField::Type::word:   out.unit = FillUnit::Word; break;
                case ::FillAlignField::Type::long_:  out.unit = FillUnit::Long; break;
            }
            out.align = f->isAligned();
            if(f->getCount())
                out.count = convertExpr(f->getCount());
            out.loc = f->location;
            return inst.fields.add(std::move(out));
        }

        fail("unsupported field definition", field->location);
    }

    // --- instantiation ---

    NodeId build(const std::vector<FieldId>& fields, DataId body)
    {
        Cursor cur{&inst.data[body].tokens, 0};
        NodeId root = instantiateFields(fields, cur, false, true,
                                        inst.data[body].tokens.empty()
                                            ? yy::location() : inst.data[body].tokens.front().item.loc);
        inst.root = root;
        return root;
    }

private:
    SymId addSym(Computation comp, yy::location loc)
    {
        Sym s;
        s.comp = std::move(comp);
        s.loc = std::move(loc);
        return inst.syms.add(std::move(s));
    }

    SymId constantInt(std::int32_t v, yy::location loc)
    {
        return addSym(CConstant{Value{v}}, std::move(loc));
    }

    ScopeId makeScope(FieldId field, yy::location loc)
    {
        Scope s;
        s.field = field;
        s.path = path;
        s.indices = indices;
        return inst.scopes.add(std::move(s));
    }

    SymId evalSym(ExprId expr, ScopeId scope, yy::location loc)
    {
        if(!expr.valid())
            return noSym;
        return addSym(CEvalExpr{expr, scope}, std::move(loc));
    }

    NodeId addNode(Node node)
    {
        NodeId id = inst.nodes.add(std::move(node));
        inst.nodes[id].start = addSym(CStart{id}, inst.nodes[id].loc);
        return id;
    }

    NodeId makeSequence(const std::vector<NodeId>& children, yy::location loc,
                        NodeKind kind = NodeKind::Sequence)
    {
        Node node;
        node.kind = kind;
        node.loc = loc;
        node.childFirst = static_cast<std::uint32_t>(inst.childIds.size());
        node.childCount = static_cast<std::uint32_t>(children.size());
        for(NodeId child : children)
            inst.childIds.push_back(child);

        NodeId id = addNode(std::move(node));

        for(std::uint32_t i = 0; i < children.size(); ++i)
        {
            inst.nodes[children[i]].parent = id;
            inst.nodes[children[i]].index = i;
        }

        inst.nodes[id].size = addSym(CSum{id}, loc);
        return id;
    }

    NodeId instantiateFields(const std::vector<FieldId>& fields, Cursor& cur,
                             bool elementMode, bool checkExtra, yy::location loc)
    {
        std::vector<NodeId> children;
        children.reserve(fields.size());
        for(FieldId field : fields)
            children.push_back(instantiateField(field, cur, elementMode));

        if(checkExtra)
        {
            cur.skipSeparators();
            if(!cur.atEnd())
                fail("extra value specified", cur.tokens->at(cur.pos).item.loc);
        }

        return makeSequence(children, std::move(loc));
    }

    NodeId instantiateField(FieldId fieldId, Cursor& cur, bool elementMode)
    {
        Field& field = inst.fields[fieldId];

        if(auto f = std::get_if<SimpleField>(&field))
            return instantiateSimpleField(fieldId, *f, cur, elementMode);

        if(auto f = std::get_if<ArrayField>(&field))
        {
            const DataItem& item = elementMode ? cur.takeItemInElement(f->loc)
                                               : cur.takeItem(f->loc);
            return instantiateArray(fieldId, *f, item);
        }

        if(auto f = std::get_if<SwitchField>(&field))
        {
            const DataItem& item = elementMode ? cur.takeItemInElement(f->loc)
                                               : cur.takeItem(f->loc);
            return instantiateSwitch(fieldId, *f, item);
        }

        if(auto f = std::get_if<LabelField>(&field))
        {
            Node node;
            node.kind = NodeKind::Label;
            node.loc = f->loc;
            NodeId id = addNode(std::move(node));
            inst.nodes[id].size = constantInt(0, f->loc);
            inst.labels[std::make_pair(f->name, path)] = id;
            return id;
        }

        if(auto f = std::get_if<FillField>(&field))
        {
            int unitBits = static_cast<int>(f->unit);
            ScopeId scope = makeScope(fieldId, f->loc);
            SymId count = f->count.valid() ? evalSym(f->count, scope, f->loc)
                                           : constantInt(1, f->loc);

            Node node;
            node.kind = f->align ? NodeKind::Align : NodeKind::Fill;
            node.loc = f->loc;
            node.value = count;
            NodeId id = addNode(std::move(node));
            if(f->align)
                inst.nodes[id].size = addSym(CAlignSize{id, unitBits}, f->loc);
            else
                inst.nodes[id].size = addSym(CFillSize{unitBits, count}, f->loc);
            return id;
        }

        fail("unsupported field", yy::location());
    }

    NodeId instantiateSimpleField(FieldId fieldId, const SimpleField& f,
                                  Cursor& cur, bool elementMode)
    {
        ScopeId scope = makeScope(fieldId, f.loc);
        bool needsValue = !f.value.valid();

        const DataItem* item = nullptr;
        if(needsValue)
        {
            item = &(elementMode ? cur.takeItemInElement(f.loc)
                                 : cur.takeItem(f.loc));
            if(item->kind != DataItemKind::Expr && item->kind != DataItemKind::Compound)
                fail("case value where a value was expected", item->loc);
        }

        switch(f.type)
        {
            case SimpleType::Rect:
            case SimpleType::Point:
                return instantiateCompoundField(fieldId, f, scope, item);

            case SimpleType::Char:
            case SimpleType::PString:
            case SimpleType::WString:
            case SimpleType::String:
            case SimpleType::CString:
            {
                ExprId valueExpr = f.value.valid() ? f.value : item->expr;
                if(item && item->kind != DataItemKind::Expr)
                    fail("compound value where a string was expected", item->loc);

                SymId value = evalSym(valueExpr, scope, f.loc);
                SymId width = noSym;
                if(f.type == SimpleType::Char)
                    width = constantInt(1, f.loc);
                else if(f.width.valid())
                    width = evalSym(f.width, scope, f.loc);

                Node node;
                node.kind = NodeKind::StringField;
                node.loc = f.loc;
                node.simpleType = f.type;
                node.attrs = f.attrs;
                node.value = value;
                node.width = width;
                NodeId id = addNode(std::move(node));
                inst.nodes[id].size = addSym(CStringSize{id}, f.loc);
                return id;
            }

            default:
            {
                ExprId valueExpr = f.value.valid() ? f.value : item->expr;
                if(item && item->kind != DataItemKind::Expr)
                    fail("compound value where an integer was expected", item->loc);

                SymId width = noSym;
                switch(f.type)
                {
                    case SimpleType::Boolean:  width = constantInt(1, f.loc); break;
                    case SimpleType::Byte:     width = constantInt(8, f.loc); break;
                    case SimpleType::Integer:  width = constantInt(16, f.loc); break;
                    case SimpleType::LongInt:  width = constantInt(32, f.loc); break;
                    case SimpleType::BitString:
                        if(!f.width.valid())
                            fail("bitstring without a length", f.loc);
                        width = evalSym(f.width, scope, f.loc);
                        break;
                    default:
                        fail("unsupported simple field type", f.loc);
                }

                Node node;
                node.kind = NodeKind::IntField;
                node.loc = f.loc;
                node.simpleType = f.type;
                node.attrs = f.attrs;
                node.width = width;
                node.value = evalSym(valueExpr, scope, f.loc);
                node.size = width;
                return addNode(std::move(node));
            }
        }
    }

    ExprId resolveNamedValue(ExprId expr, ScopeId scope, int depth)
    {
        if(depth > 64)
            fail("recursive named value", inst.exprs[expr].loc);

        const Expr& e = inst.exprs[expr];
        if(e.kind != ExprKind::Identifier || !e.args.empty())
            return expr;

        const Scope& s = inst.scopes[scope];
        if(!s.field.valid())
            return expr;
        if(!std::holds_alternative<SimpleField>(inst.fields[s.field]))
            return expr;

        const SimpleField& field = std::get<SimpleField>(inst.fields[s.field]);
        for(const auto& named : field.namedValues)
            if(named.first == e.text)
                return resolveNamedValue(named.second, scope, depth + 1);
        return expr;
    }

    std::vector<ExprId> compoundComponents(DataId compound, yy::location loc)
    {
        std::vector<ExprId> out;
        for(const DataToken& token : inst.data[compound].tokens)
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

    NodeId instantiateCompoundField(FieldId fieldId, const SimpleField& f,
                                    ScopeId scope, const DataItem* item)
    {
        std::vector<ExprId> components;
        if(item)
        {
            if(item->kind == DataItemKind::Compound)
                components = compoundComponents(item->compound, item->loc);
            else
            {
                ExprId resolved = resolveNamedValue(item->expr, scope, 0);
                const Expr& e = inst.exprs[resolved];
                if(e.kind != ExprKind::Compound)
                    fail("expected a compound value", item->loc);
                components = e.args;
            }
        }
        else
        {
            ExprId resolved = resolveNamedValue(f.value, scope, 0);
            const Expr& e = inst.exprs[resolved];
            if(e.kind != ExprKind::Compound)
                fail("expected a compound value", f.loc);
            components = e.args;
        }

        std::size_t expected = f.type == SimpleType::Rect ? 4 : 2;
        if(components.size() != expected)
            fail(f.type == SimpleType::Rect ? "expected rect {t,l,b,r}"
                                            : "expected point {v,h}", f.loc);

        std::vector<NodeId> children;
        for(ExprId component : components)
        {
            Node node;
            node.kind = NodeKind::IntField;
            node.loc = f.loc;
            node.simpleType = SimpleType::Integer;
            node.width = constantInt(16, f.loc);
            node.value = evalSym(component, scope, f.loc);
            node.size = node.width;
            children.push_back(addNode(std::move(node)));
        }

        return makeSequence(children, f.loc, NodeKind::Compound);
    }

    std::uint32_t countSlots(const std::vector<FieldId>& fields) const
    {
        std::uint32_t n = 0;
        for(FieldId id : fields)
        {
            const Field& f = inst.fields[id];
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

    NodeId instantiateArray(FieldId fieldId, const ArrayField& f, const DataItem& item)
    {
        if(item.kind != DataItemKind::Compound)
            fail("expected { ... } for array " + f.name, item.loc);

        const std::vector<DataToken>& tokens = inst.data[item.compound].tokens;
        Cursor cur{&tokens, 0};

        std::vector<int32_t> savedPath = path;
        std::map<std::string, std::int32_t> savedIndices = indices;

        std::vector<NodeId> elements;
        std::uint32_t slots = countSlots(f.fields);

        if(slots == 0)
        {
            // All-constant elements: the separators alone determine the count.
            std::uint32_t commas = 0, semis = 0;
            for(const DataToken& t : tokens)
            {
                if(t.kind == DataTokenKind::Item)
                    fail("extra value specified", t.item.loc);
                if(t.kind == DataTokenKind::Comma)
                    ++commas;
                else if(t.kind == DataTokenKind::Semicolon)
                    ++semis;
            }

            std::uint32_t count = semis > 0 ? semis : (commas > 0 ? commas + 1 : 0);
            for(std::uint32_t i = 0; i < count; ++i)
            {
                path = savedPath;
                indices = savedIndices;
                if(!f.name.empty())
                    indices[f.name] = static_cast<std::int32_t>(i + 1);
                path.push_back(static_cast<std::int32_t>(i + 1));
                elements.push_back(instantiateFields(f.fields, cur, true, false, f.loc));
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

                elements.push_back(instantiateFields(f.fields, cur, true, false, f.loc));

                if(!cur.atEnd() && (cur.isComma() || cur.isSemicolon()))
                    cur.consumeDelimiter();
            }
        }

        path = savedPath;
        indices = savedIndices;

        if(!f.name.empty())
        {
            auto key = std::make_pair(f.name, savedPath);
            inst.counts[key] = static_cast<std::uint32_t>(elements.size());

            if(f.count.valid())
            {
                ScopeId scope = makeScope(fieldId, f.loc);
                SymId declared = evalSym(f.count, scope, f.loc);
                inst.arrayConstraints.push_back(
                    ResourceInstance::ArrayConstraint{
                        declared, static_cast<std::uint32_t>(elements.size()), f.loc});
            }
        }

        return makeSequence(elements, f.loc, NodeKind::Array);
    }

    NodeId instantiateSwitch(FieldId, const SwitchField& f, const DataItem& item)
    {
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

        Cursor body{&inst.data[item.caseBody].tokens, 0};
        NodeId caseNode = instantiateFields(selected->fields, body, false, true,
                                            selected->loc);

        Node node;
        node.kind = NodeKind::Switch;
        node.loc = f.loc;
        NodeId id = addNode(std::move(node));

        inst.nodes[caseNode].parent = id;
        inst.nodes[caseNode].index = 0;
        inst.nodes[id].childFirst = static_cast<std::uint32_t>(inst.childIds.size());
        inst.nodes[id].childCount = 1;
        inst.childIds.push_back(caseNode);
        inst.nodes[id].size = addSym(CSum{id}, f.loc);
        return id;
    }

    ResourceInstance& inst;
    Context& ctx;
    std::vector<std::int32_t> path;
    std::map<std::string, std::int32_t> indices;
};

// ---------------------------------------------------------------------------
// Evaluator
// ---------------------------------------------------------------------------

class Evaluator
{
public:
    Evaluator(ResourceInstance& inst, Context& ctx)
        : inst(inst), ctx(ctx)
    {}

    std::size_t forceRootSize()
    {
        std::int32_t bits = forceInt(inst.rootSize);
        if(bits < 0)
            fail("negative resource size", inst.nodes[inst.root].loc);
        if(static_cast<std::uint64_t>(bits) > inst.maxBits)
        {
            std::ostringstream msg;
            msg << "resource size " << bits << " bits exceeds the limit of "
                << inst.maxBits << " bits";
            fail(msg.str(), inst.nodes[inst.root].loc);
        }
        return static_cast<std::size_t>(bits);
    }

    void checkArrayConstraints()
    {
        for(const auto& c : inst.arrayConstraints)
        {
            std::int32_t declared = forceInt(c.declared);
            if(declared < 0 || static_cast<std::uint32_t>(declared) != c.actual)
            {
                std::ostringstream msg;
                msg << "array count is " << c.actual << " but the type says "
                    << declared;
                ctx.error(msg.str(), c.loc);
            }
        }
    }

    std::string emit()
    {
        emitNode(inst.root);
        std::size_t expected = static_cast<std::size_t>(forceInt(inst.rootSize));
        if(writer.sizeBits() != expected)
        {
            std::ostringstream msg;
            msg << "internal size mismatch: wrote " << writer.sizeBits()
                << " bits, expected " << expected;
            ctx.error(msg.str(), inst.nodes[inst.root].loc);
        }
        return writer.data();
    }

    std::string dump()
    {
        std::ostringstream out;
        dumpNode(out, inst.root, 0);
        return out.str();
    }

    bool hadError() const { return ctx.hadError; }

private:
    // --- forcing ---

    Value force(SymId id)
    {
        Sym& sym = inst.syms[id];
        switch(sym.state)
        {
            case SymState::Known:
                return sym.value;

            case SymState::Failed:
                throw EvalError("value could not be computed", sym.loc);

            case SymState::Evaluating:
            {
                auto it = std::find(stack.begin(), stack.end(), id);
                std::vector<SymId> cycle(it, stack.end());
                std::ostringstream msg;
                msg << "cyclic dependency";
                for(SymId s : cycle)
                    msg << " -> sym#" << s.value;
                throw CycleError(msg.str(), sym.loc, std::move(cycle));
            }

            case SymState::Unknown:
            {
                sym.state = SymState::Evaluating;
                stack.push_back(id);
                try
                {
                    Value v = compute(id);
                    stack.pop_back();
                    sym.value = std::move(v);
                    sym.state = SymState::Known;
                    return sym.value;
                }
                catch(CycleError&)
                {
                    stack.pop_back();
                    sym.state = SymState::Unknown;
                    throw;
                }
                catch(...)
                {
                    stack.pop_back();
                    sym.state = SymState::Failed;
                    throw;
                }
            }
        }
        throw std::logic_error("unreachable");
    }

    std::int32_t forceInt(SymId id)
    {
        return toInt(force(id), inst.syms[id].loc);
    }

    Value compute(SymId id)
    {
        const Sym& sym = inst.syms[id];
        return std::visit(
            [&](const auto& c) -> Value
            {
                using T = std::decay_t<decltype(c)>;

                if constexpr(std::is_same_v<T, CConstant>)
                    return c.value;

                else if constexpr(std::is_same_v<T, CEvalExpr>)
                    return evalExpr(c.expr, c.scope, 0);

                else if constexpr(std::is_same_v<T, CBinary>)
                    return applyBinary(c.op, force(c.a), force(c.b), sym.loc);

                else if constexpr(std::is_same_v<T, CUnary>)
                {
                    std::int32_t v = toInt(force(c.a), sym.loc);
                    if(c.op == UnOp::Neg)
                        return Value{static_cast<std::int32_t>(-static_cast<std::uint32_t>(v))};
                    return Value{static_cast<std::int32_t>(~static_cast<std::uint32_t>(v))};
                }

                else if constexpr(std::is_same_v<T, CStart>)
                    return Value{static_cast<std::int32_t>(computeStart(c.node))};

                else if constexpr(std::is_same_v<T, CPeek>)
                {
                    std::int32_t address = forceInt(c.address);
                    std::int32_t offset = forceInt(c.offset);
                    std::int32_t width = forceInt(c.width);
                    return Value{readBits(static_cast<std::int64_t>(address) + offset,
                                          width, sym.loc)};
                }

                else if constexpr(std::is_same_v<T, CSum>)
                {
                    std::uint64_t total = 0;
                    std::uint32_t n = inst.nodes[c.node].childCount;
                    for(std::uint32_t i = 0; i < n; ++i)
                        total += static_cast<std::uint32_t>(
                            forceInt(inst.nodes[inst.child(c.node, i)].size));
                    if(total > static_cast<std::uint64_t>(std::numeric_limits<std::int32_t>::max()))
                        fail("layout size overflow", sym.loc);
                    return Value{static_cast<std::int32_t>(total)};
                }

                else if constexpr(std::is_same_v<T, CFillSize>)
                {
                    std::int32_t count = forceInt(c.count);
                    if(count < 0)
                        fail("negative fill count", sym.loc);
                    return Value{static_cast<std::int32_t>(
                        static_cast<std::uint64_t>(count) * c.unitBits)};
                }

                else if constexpr(std::is_same_v<T, CAlignSize>)
                {
                    if(c.boundaryBits <= 0)
                        fail("invalid alignment", sym.loc);
                    std::uint64_t pos = startOf(c.node);
                    std::uint64_t pad = (c.boundaryBits - pos % c.boundaryBits)
                                        % c.boundaryBits;
                    return Value{static_cast<std::int32_t>(pad)};
                }

                else if constexpr(std::is_same_v<T, CStringSize>)
                {
                    return Value{static_cast<std::int32_t>(
                        static_cast<std::uint64_t>(prepareString(c.node).size()) * 8
                        + stringPrefixBits(inst.nodes[c.node].simpleType))};
                }

                else
                {
                    static_assert(sizeof(T) == 0, "unhandled computation");
                }
            },
            sym.comp);
    }

    Value applyBinary(BinOp op, Value a, Value b, yy::location loc)
    {
        if(op == BinOp::Concat)
            return Value{toString(a, loc) + toString(b, loc)};

        std::int32_t x = toInt(a, loc);
        std::int32_t y = toInt(b, loc);
        std::uint32_t ux = static_cast<std::uint32_t>(x);
        std::uint32_t uy = static_cast<std::uint32_t>(y);

        switch(op)
        {
            case BinOp::Xor: return Value{static_cast<std::int32_t>(ux ^ uy)};
            case BinOp::Or:  return Value{static_cast<std::int32_t>(ux | uy)};
            case BinOp::And: return Value{static_cast<std::int32_t>(ux & uy)};
            case BinOp::Shl:
                if(y < 0 || y > 31)
                    fail("shift count out of range", loc);
                return Value{static_cast<std::int32_t>(ux << y)};
            case BinOp::Shr:
                if(y < 0 || y > 31)
                    fail("shift count out of range", loc);
                return Value{static_cast<std::int32_t>(ux >> y)};
            case BinOp::Eq:  return Value{x == y ? 1 : 0};
            case BinOp::Ne:  return Value{x != y ? 1 : 0};
            case BinOp::Add: return Value{static_cast<std::int32_t>(ux + uy)};
            case BinOp::Sub: return Value{static_cast<std::int32_t>(ux - uy)};
            case BinOp::Mul: return Value{static_cast<std::int32_t>(ux * uy)};
            case BinOp::Div:
                if(y == 0)
                    fail("division by zero", loc);
                return Value{static_cast<std::int32_t>(x / y)};
            case BinOp::Concat:
                break;
        }
        fail("invalid binary operation", loc);
    }

    // --- expressions ---

    Value evalExpr(ExprId id, ScopeId scope, int depth)
    {
        if(depth > 256)
            fail("expression nesting too deep", inst.exprs[id].loc);

        const Expr& e = inst.exprs[id];
        switch(e.kind)
        {
            case ExprKind::IntLit:
                return Value{e.intValue};

            case ExprKind::StringLit:
                return Value{e.text};

            case ExprKind::Compound:
                fail("compound value used as a scalar", e.loc);

            case ExprKind::Binary:
            {
                Value a = evalExpr(e.args[0], scope, depth + 1);
                Value b = evalExpr(e.args[1], scope, depth + 1);
                return applyBinary(e.binOp, std::move(a), std::move(b), e.loc);
            }

            case ExprKind::Unary:
            {
                std::int32_t v = toInt(evalExpr(e.args[0], scope, depth + 1), e.loc);
                if(e.unOp == UnOp::Neg)
                    return Value{static_cast<std::int32_t>(-static_cast<std::uint32_t>(v))};
                return Value{static_cast<std::int32_t>(~static_cast<std::uint32_t>(v))};
            }

            case ExprKind::Identifier:
                return evalIdentifier(e, scope, depth);

            case ExprKind::CountOf:
                return Value{evalCountOf(e, scope, depth)};

            case ExprKind::ArrayIndex:
                return Value{lookupArrayIndex(e.text, scope)};

            case ExprKind::Peek:
            {
                std::int32_t address = toInt(evalExpr(e.args[0], scope, depth + 1), e.loc);
                std::int32_t offset = toInt(evalExpr(e.args[1], scope, depth + 1), e.loc);
                std::int32_t width = toInt(evalExpr(e.args[2], scope, depth + 1), e.loc);
                return Value{readBits(static_cast<std::int64_t>(address) + offset,
                                      width, e.loc)};
            }

            case ExprKind::ReadFile:
            {
                std::string filename = toString(evalExpr(e.args[0], scope, depth + 1), e.loc);
                std::ifstream in(filename, std::ios::binary);
                if(!in)
                    fail("could not $$read file " + filename, e.loc);
                return Value{std::string(std::istreambuf_iterator<char>(in),
                                         std::istreambuf_iterator<char>())};
            }
        }
        fail("unsupported expression", e.loc);
    }

    Value evalIdentifier(const Expr& e, ScopeId scope, int depth)
    {
        // A field-local named value shadows a label of the same name.
        if(e.args.empty())
        {
            const Scope& s = inst.scopes[scope];
            if(s.field.valid()
               && std::holds_alternative<SimpleField>(inst.fields[s.field]))
            {
                const SimpleField& field = std::get<SimpleField>(inst.fields[s.field]);
                for(const auto& named : field.namedValues)
                    if(named.first == e.text)
                        return evalExpr(named.second, scope, depth + 1);
            }
        }

        std::vector<std::int32_t> subscripts;
        if(e.args.empty())
            subscripts = inst.scopes[scope].path;
        else
            for(ExprId arg : e.args)
                subscripts.push_back(toInt(evalExpr(arg, scope, depth + 1), e.loc));

        // Exact match, then walk out of enclosing arrays.
        std::vector<std::int32_t> key = subscripts;
        for(;;)
        {
            auto it = inst.labels.find(std::make_pair(e.text, key));
            if(it != inst.labels.end())
                return Value{static_cast<std::int32_t>(startOf(it->second))};

            if(e.args.empty() && !key.empty())
            {
                key.pop_back();
                continue;
            }
            break;
        }

        fail("label \"" + e.text + "\" is not defined", e.loc);
    }

    std::int32_t evalCountOf(const Expr& e, ScopeId scope, int depth)
    {
        std::vector<std::int32_t> subscripts;
        if(e.args.empty())
            subscripts = inst.scopes[scope].path;
        else
            for(ExprId arg : e.args)
                subscripts.push_back(toInt(evalExpr(arg, scope, depth + 1), e.loc));

        std::vector<std::int32_t> key = subscripts;
        for(;;)
        {
            auto it = inst.counts.find(std::make_pair(e.text, key));
            if(it != inst.counts.end())
                return static_cast<std::int32_t>(it->second);

            if(key.empty())
                break;
            key.pop_back();
        }

        fail("unknown array \"" + e.text + "\"", e.loc);
    }

    std::int32_t lookupArrayIndex(const std::string& name, ScopeId scope) const
    {
        const Scope& s = inst.scopes[scope];
        auto it = s.indices.find(name);
        return it == s.indices.end() ? 0 : it->second;
    }

    // --- positions and sizes ---

    std::uint64_t startOf(NodeId node)
    {
        return static_cast<std::uint32_t>(forceInt(inst.nodes[node].start));
    }

    // start(node) = start(parent) + sum of sizes of preceding siblings.
    std::uint64_t computeStart(NodeId node)
    {
        if(node == inst.root)
            return 0;

        const Node& n = inst.nodes[node];
        if(!n.parent.valid())
            return 0;

        std::uint64_t start = startOf(n.parent);
        for(std::uint32_t i = 0; i < n.index; ++i)
            start += sizeOf(inst.child(n.parent, i));
        return start;
    }

    std::uint64_t sizeOf(NodeId node)
    {
        return static_cast<std::uint32_t>(forceInt(inst.nodes[node].size));
    }

    // --- strings ---

    static unsigned stringPrefixBits(SimpleType type)
    {
        switch(type)
        {
            case SimpleType::PString: return 8;
            case SimpleType::WString: return 16;
            default: return 0;
        }
    }

    std::string prepareString(NodeId nodeId)
    {
        auto cached = stringCache.find(nodeId);
        if(cached != stringCache.end())
            return cached->second;

        const Node& node = inst.nodes[nodeId];
        std::string str = toString(force(node.value), node.loc);

        int declared = -1;
        if(node.width.valid())
        {
            bool fellBack = stringFallback.count(nodeId) != 0;
            if(!fellBack)
            {
                try
                {
                    declared = forceInt(node.width);
                }
                catch(CycleError&)
                {
                    // A self-referential declared length (ppat idiom) has no
                    // unique solution. The supplied content is the sensible
                    // base, matching Apple Rez.
                    stringFallback[nodeId] = true;
                    fellBack = true;
                    declared = -1;
                }
            }

            if(declared < 0 && !fellBack)
                fail("negative string length", node.loc);
        }

        if(declared >= 0)
        {
            // pstring/wstring cap their content; do not pad beyond the cap.
            std::size_t effective = static_cast<std::size_t>(declared);
            if(node.simpleType == SimpleType::PString)
                effective = std::min<std::size_t>(effective, 255);
            else if(node.simpleType == SimpleType::WString)
                effective = std::min<std::size_t>(effective, 65535);

            std::uint64_t totalBits =
                (static_cast<std::uint64_t>(effective) + stringPrefixBits(node.simpleType) / 8)
                * 8;
            if(totalBits > inst.maxBits)
                fail("string length exceeds the resource size limit", node.loc);

            if(effective < str.size())
                str.erase(str.begin() + effective, str.end());
            else
                str.append(effective - str.size(), '\0');
        }

        switch(node.simpleType)
        {
            case SimpleType::PString:
                if(str.size() > 255)
                    str.erase(str.begin() + 255, str.end());
                break;
            case SimpleType::WString:
                if(str.size() > 65535)
                    str.erase(str.begin() + 65535, str.end());
                break;
            case SimpleType::CString:
                if(declared >= 0)
                {
                    if(str.empty())
                    {
                        // A zero-length cstring has no terminator.
                    }
                    else
                        str.back() = '\0';
                }
                else if(str.empty() || str.back() != '\0')
                    str.push_back('\0');
                break;
            default:
                break;
        }

        stringCache[nodeId] = str;
        return str;
    }

    // --- bit reads ---

    std::int32_t readBits(std::int64_t pos, std::int32_t nBits, yy::location loc)
    {
        if(nBits < 0 || nBits > 32)
            fail("invalid peek width", loc);
        if(pos < 0)
            fail("negative peek position", loc);

        std::uint64_t value = 0;
        if(writer.read(static_cast<std::size_t>(pos), static_cast<unsigned>(nBits), value))
            return static_cast<std::int32_t>(value);

        // The requested bits have not been emitted yet. Read them symbolically.
        std::size_t remaining = static_cast<std::size_t>(nBits);
        std::size_t p = static_cast<std::size_t>(pos);
        while(remaining > 0)
        {
            NodeId node = findContaining(inst.root, p, loc);
            std::size_t nodeStart = startOf(node);
            std::size_t nodeSize = sizeOf(node);
            std::size_t offset = p - nodeStart;

            if(nodeSize == 0)
            {
                // A label occupies no space; move to the next bit.
                ++p;
                continue;
            }

            std::size_t take = std::min(remaining, nodeSize - offset);
            if(take > 32)
                take = 32;
            std::uint64_t part = readNodeBits(node, offset, take, loc);
            value = (value << take) | (part & mask(take));
            p += take;
            remaining -= take;
        }
        return static_cast<std::int32_t>(value);
    }

    static std::uint64_t mask(unsigned n)
    {
        return n >= 64 ? ~std::uint64_t{0} : ((std::uint64_t{1} << n) - 1);
    }

    NodeId findContaining(NodeId node, std::size_t pos, yy::location loc)
    {
        const Node& n = inst.nodes[node];
        if(n.childCount == 0)
            return node;

        std::uint64_t start = startOf(node);
        for(std::uint32_t i = 0; i < n.childCount; ++i)
        {
            NodeId child = inst.child(node, i);
            std::uint64_t cs = startOf(child);
            if(pos < cs)
                break;
            std::uint64_t ce = cs + sizeOf(child);
            if(pos < ce)
                return findContaining(child, pos, loc);
        }

        // A bit inside the node but not inside any child is padding. Return the
        // container; readNodeBits() treats it as zero.
        if(pos >= start && pos < start + sizeOf(node))
            return node;

        fail("peek outside the resource", loc);
    }

    std::uint64_t readNodeBits(NodeId nodeId, std::size_t offset, unsigned nBits,
                               yy::location loc)
    {
        const Node& node = inst.nodes[nodeId];
        switch(node.kind)
        {
            case NodeKind::IntField:
            {
                std::size_t width = static_cast<std::size_t>(forceInt(node.width));
                if(offset + nBits > width)
                    fail("peek crosses a field boundary", loc);
                std::uint64_t value = static_cast<std::uint64_t>(
                    static_cast<std::int64_t>(forceInt(node.value)));
                return (value >> (width - offset - nBits)) & mask(nBits);
            }

            case NodeKind::StringField:
            {
                std::string str = prepareString(nodeId);
                unsigned prefix = stringPrefixBits(node.simpleType);
                if(offset < prefix)
                {
                    std::uint64_t len = str.size();
                    return (len >> (prefix - offset - nBits)) & mask(nBits);
                }
                std::size_t byteOffset = (offset - prefix) / 8;
                unsigned bitInByte = static_cast<unsigned>((offset - prefix) % 8);
                std::uint64_t value = 0;
                for(unsigned i = 0; i < nBits; ++i)
                {
                    std::size_t bit = bitInByte + i;
                    std::size_t byte = byteOffset + bit / 8;
                    unsigned b = byte < str.size()
                                    ? (static_cast<unsigned char>(str[byte]) >> (7 - bit % 8)) & 1u
                                    : 0u;
                    value = (value << 1) | b;
                }
                return value;
            }

            case NodeKind::Fill:
            case NodeKind::Align:
                return 0;

            case NodeKind::Label:
                return 0;

            case NodeKind::Switch:
                return readNodeBits(inst.child(nodeId, 0), offset, nBits, loc);

            case NodeKind::Sequence:
            case NodeKind::Compound:
            case NodeKind::Array:
            {
                std::size_t local = offset;
                for(std::uint32_t i = 0; i < node.childCount; ++i)
                {
                    NodeId child = inst.child(nodeId, i);
                    std::size_t childSize = sizeOf(child);
                    if(local + nBits <= childSize)
                        return readNodeBits(child, local, nBits, loc);
                    if(local < childSize)
                    {
                        // Spans several children; read bit by bit. This is rare
                        // and only used by forward peeks.
                        std::uint64_t value = 0;
                        std::size_t p = offset;
                        for(unsigned j = 0; j < nBits; ++j)
                        {
                            NodeId c = findContaining(nodeId, p, loc);
                            std::size_t off = p - startOf(c);
                            std::uint64_t bit = readNodeBits(c, off, 1, loc);
                            value = (value << 1) | (bit & 1u);
                            ++p;
                        }
                        return value;
                    }
                    local -= childSize;
                }
                return 0;
            }
        }
        return 0;
    }

    // --- emission ---

    void emitNode(NodeId id)
    {
        const Node& node = inst.nodes[id];
        switch(node.kind)
        {
            case NodeKind::Sequence:
            case NodeKind::Compound:
            case NodeKind::Array:
                for(std::uint32_t i = 0; i < node.childCount; ++i)
                    emitNode(inst.child(id, i));
                break;

            case NodeKind::Switch:
                emitNode(inst.child(id, 0));
                break;

            case NodeKind::Label:
                break;

            case NodeKind::Fill:
            case NodeKind::Align:
                writer.writeZeroBits(static_cast<std::size_t>(sizeOf(id)));
                break;

            case NodeKind::IntField:
            {
                std::int32_t width = forceInt(node.width);
                if(width < 0 || width > 64)
                    fail("invalid integer width", node.loc);
                std::int64_t value = forceInt(node.value);
                writer.writeBits(static_cast<std::uint64_t>(value),
                                 static_cast<unsigned>(width));
                break;
            }

            case NodeKind::StringField:
            {
                std::string str = prepareString(id);
                if(node.simpleType == SimpleType::PString)
                    writer.writeBits(str.size(), 8);
                else if(node.simpleType == SimpleType::WString)
                    writer.writeBits(str.size(), 16);
                for(unsigned char c : str)
                    writer.writeBits(c, 8);
                break;
            }
        }
    }

    void dumpNode(std::ostringstream& out, NodeId id, int depth)
    {
        const Node& n = inst.nodes[id];
        out << std::string(depth * 2, ' ');
        const char* kind = "?";
        switch(n.kind)
        {
            case NodeKind::Sequence: kind = "sequence"; break;
            case NodeKind::IntField: kind = "int"; break;
            case NodeKind::Compound: kind = "compound"; break;
            case NodeKind::StringField: kind = "string"; break;
            case NodeKind::Array: kind = "array"; break;
            case NodeKind::Switch: kind = "switch"; break;
            case NodeKind::Label: kind = "label"; break;
            case NodeKind::Fill: kind = "fill"; break;
            case NodeKind::Align: kind = "align"; break;
        }
        out << kind << " #" << id.value;
        try
        {
            out << " start=" << startOf(id) << " size=" << sizeOf(id);
        }
        catch(const EvalError&)
        {
            out << " start=? size=?";
        }
        out << "\n";
        for(std::uint32_t i = 0; i < n.childCount; ++i)
            dumpNode(out, inst.child(id, i), depth + 1);
    }

    ResourceInstance& inst;
    Context& ctx;
    BitWriter writer;
    std::vector<SymId> stack;
    std::map<NodeId, bool> stringFallback;
    std::map<NodeId, std::string> stringCache;
};

} // namespace

CompileResult compileResource(const TypeDefinitionPtr& type,
                              const CompoundExprPtr& body,
                              const DiagnosticSink& sink,
                              std::size_t maxBytes)
{
    CompileResult result;
    Context ctx(sink);

    try
    {
        ResourceInstance inst;
        inst.maxBits = maxBytes > std::numeric_limits<std::size_t>::max() / 8
                           ? std::numeric_limits<std::size_t>::max()
                           : maxBytes * 8;

        Compiler compiler(inst, ctx);
        std::vector<FieldId> fields = compiler.convertFields(type->getFields());
        DataId bodyId = compiler.convertCompound(body);

        NodeId root = compiler.build(fields, bodyId);
        inst.root = root;
        inst.rootSize = inst.nodes[root].size;

        Evaluator evaluator(inst, ctx);
        evaluator.checkArrayConstraints();
        evaluator.forceRootSize();
        result.data = evaluator.emit();
        result.layout = evaluator.dump();
        result.ok = !ctx.hadError;
    }
    catch(const EvalError& e)
    {
        ctx.error(e.what(), e.location);
        result.ok = false;
    }
    catch(const std::exception& e)
    {
        ctx.error(e.what(), yy::location());
        result.ok = false;
    }

    return result;
}

} // namespace rez
