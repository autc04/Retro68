%require "3.0.2"
%defines
%define parser_class_name {RezParser}
%skeleton "lalr1.cc"

%locations;

%define api.token.constructor
%define api.value.type variant
%define parse.assert

%token<std::string> IDENTIFIER;
%token<int> CHARLIT;
%token<std::string> STRINGLIT;
%token<int> INTLIT;

%token<std::string> BADTOKEN;


%token LEFTBRACE "{";
%token RIGHTBRACE "}";
%token LEFTBRACKET "[";
%token RIGHTBRACKET "]";
%token LEFTPAREN "(";
%token RIGHTPAREN ")";
%token SEMICOLON ";";
%token COMMA ",";
%token PLUS "+";
%token MINUS "-";
%token DIVIDE "/";
%token STAR "*";
%token ASSIGN "=";
%token COLON ":";
%token SHIFTLEFT "<<";
%token SHIFTRIGHT ">>";
%token LESS "<";
%token LESSEQUAL "<=";
%token GREATER ">";
%token GREATEREQUAL ">=";
%token EQUAL "==";
%token NOTEQUAL "!=";
%token PERCENT "%";
%token AND "&";
%token OR "|";
%token XOR "^";
%token COMPL "~";
%token DOLLAR "$";

%token TYPE "type";
%token RESOURCE "resource";
%token DATA "data";
%token READ "read";
%token INCLUDE "include";
%token CHANGE "change";
%token DELETE "delete";


%token ARRAY "array";
%token SWITCH "switch";
%token CASE "case";
%token AS "as";
%token FILL "fill";
%token ALIGN "align";
%token HEX "hex";
%token KEY "key";
%token WIDE "wide";
%token LITERAL "literal";
%token UNSIGNED "unsigned";
%token BINARY "binary";

%token BOOLEAN "boolean";
%token BIT "bit";
%token NIBBLE "nibble";
%token BYTE "byte";
%token CHAR "char";
%token WORD "word";
%token INTEGER "integer";
%token LONG "long";
%token LONGINT "longint";
%token PSTRING "pstring";
%token WSTRING "wstring";
%token CSTRING "cstring";
%token STRING "string";
%token POINT "point";
%token RECT "rect";
%token BITSTRING "bitstring";

%token FUN_COUNTOF "$$countof";
%token FUN_ARRAYINDEX "$$arrayindex";
%token FUN_READ "$$read";
%token FUN_BITFIELD "$$bitfield";
%token FUN_WORD "$$word";
%token FUN_BYTE "$$byte";
%token FUN_LONG "$$long";
%token FUN_PACKEDSIZE "$$packedsize";

%param { RezLexer& lexer }
%param { RezWorld& world }

%code requires {
	#include <cstdint>
	#include <memory>
	#include <string>
	#include <vector>

	#include "Core/Model.h"
	#include "ResSpec.h"
	#include "TypeSpec.h"

	#define YY_NULLPTR nullptr
	class RezLexer;
	class RezWorld;

	using SimpleFieldBuilder = std::shared_ptr<rez::SimpleField>;
	using DataCompoundBuilder = std::shared_ptr<rez::DataCompound>;
}

%code provides {
	using yy::RezParser;

	class RezSymbol : public yy::RezParser::symbol_type
	{
	public:
		RezSymbol() = default;
		RezSymbol(yy::RezParser::symbol_type&& x) : yy::RezParser::symbol_type(std::move(x)) {}
	};
}

%code {
	#include "RezLexer.h"
	#include "RezWorld.h"
	#include "Diagnostic.h"

	static yy::RezParser::symbol_type yylex(RezLexer& lexer, RezWorld&)
	{
		return lexer.nextToken();
	}

	void yy::RezParser::error(const location_type& loc, std::string const& err)
	{
		world.problem(Diagnostic(Diagnostic::error, err, loc));
	}

	static std::string fromHex(std::string hex)
	{
		std::string bin;
		int nibble = 0;
		bool haveNibble = false;
		for(std::string::iterator p = hex.begin(); p != hex.end(); ++p)
		{
			if(std::isspace(*p))
				continue;
			assert(isdigit(*p) || (tolower(*p) >= 'a' && tolower(*p) <= 'f'));
			int digit;
			if(isdigit(*p))
				digit = *p - '0';
			else
				digit = tolower(*p) - 'a' + 0xA;

			if(haveNibble)
			{
				bin += (char) ((nibble << 4) | digit);
				haveNibble = false;
			}
			else
			{
				nibble = digit;
				haveNibble = true;
			}
		}
		return bin;
	}
}

%%
%start rez;

rez	: %empty
	| rez type_definition ";"
	| rez resource ";"
	| rez data ";"
	;

type_definition	: "type" type_spec
					{ world.beginType($2); }
				  "{" field_definitions "}"
					{ world.endType(@1); }
				| "type" type_spec "as" type_spec
					{ world.addTypeAlias($2, $4, @4); }
				;

%type <ResType> res_type;
res_type : CHARLIT { $$ = ResType($1); }
         | INTLIT  { $$ = ResType($1); }
         ;

%type <TypeSpec> type_spec;
type_spec : res_type { $$ = TypeSpec($res_type); }
		  | res_type "(" INTLIT ")" { $$ = TypeSpec($res_type, $INTLIT); }
		  ;

field_definitions	: %empty
					| field_definitions identifier ":" { world.addLabelToCurrent($2, @2); }
					| field_definitions ";"
					| field_definitions field_definition ";" { world.addFieldToCurrent($2); }
					;

%type <rez::FieldId> field_definition;
field_definition: simple_field_definition { $$ = world.addSimpleField(std::move($1), @1); }
				| array_definition			{ $$ = $1; }
				| switch_definition			{ $$ = $1; }
				| fill_statement			{ $$ = $1; }
				| align_statement			{ $$ = $1; }
				;

%type <SimpleFieldBuilder> simple_field_definition;
simple_field_definition:
	field_attributes simpletype array_count_opt value_spec_opt
	{
		$$ = std::make_shared<rez::SimpleField>();
		$$->attrs = $1;
		$$->type = $2;
		$$->width = $3;
		$$->value = $4;
		$$->loc = @1;
	}
	| simple_field_definition identifier
	{ $$ = $1; world.addNamedValue(*$$, $2); }
	| simple_field_definition identifier "=" value
	{ $$ = $1; world.addNamedValue(*$$, $2, $4); }
	| simple_field_definition "," identifier
	{ $$ = $1; world.addNamedValue(*$$, $3); }
	| simple_field_definition "," identifier "=" value
	{ $$ = $1; world.addNamedValue(*$$, $3, $5); }
	;

%type <rez::ExprId> array_count array_count_opt value_spec_opt value;
%type <rez::ExprId> expression expression1 expression2 ;
%type <rez::ExprId> expression3 expression3a expression4 expression5 ;
%type <rez::ExprId> expression6 expression7 expression8;

value_spec_opt	: %empty { $$ = rez::noExpr; } | "=" value { $$ = $2; } ;

%type <rez::SimpleType> simpletype;
simpletype	: "boolean"		{ $$ = rez::SimpleType::Boolean; }
			| "byte"		{ $$ = rez::SimpleType::Byte; }
			| "integer"		{ $$ = rez::SimpleType::Integer; }
			| "longint"		{ $$ = rez::SimpleType::LongInt; }
			| "rect"		{ $$ = rez::SimpleType::Rect; }
			| "point"		{ $$ = rez::SimpleType::Point; }
			| "char"		{ $$ = rez::SimpleType::Char; }
			| "pstring" 	{ $$ = rez::SimpleType::PString; }
			| "wstring"		{ $$ = rez::SimpleType::WString; }
			| "cstring"		{ $$ = rez::SimpleType::CString; }
			| "string"		{ $$ = rez::SimpleType::String; }
			| "bitstring"	{ $$ = rez::SimpleType::BitString; }
			;

%type <rez::FieldId> fill_statement align_statement;
fill_statement	: "fill" fill_unit array_count_opt
				{ $$ = world.addFillField($2, $3, false, @1); }
				;
align_statement	: "align" fill_unit
				{ $$ = world.addFillField($2, rez::noExpr, true, @1); }
				;

%type <rez::FillUnit> fill_unit;
fill_unit	: "bit"		{ $$ = rez::FillUnit::Bit; }
			| "nibble"	{ $$ = rez::FillUnit::Nibble; }
			| "byte"	{ $$ = rez::FillUnit::Byte; }
			| "word"	{ $$ = rez::FillUnit::Word; }
			| "long"	{ $$ = rez::FillUnit::Long; }
			;

%type <rez::FieldId> array_definition;
array_definition:
	array_attributes "array" array_name_opt array_count_opt
	{ world.beginArray($1, $3, $4, @2); }
	"{" field_definitions "}"
	{ $$ = world.endArray(@1); }
	;

array_count : "[" expression "]" { $$ = $2; }
array_count_opt : %empty { $$ = rez::noExpr; } | array_count { $$ = $1; };

%type <std::string> array_name_opt;
array_name_opt : %empty { $$ = ""; } | identifier { $$ = $1; } ;

%type <bool> array_attributes;
array_attributes: %empty { $$ = false; } | "wide" { $$ = true; } ;

%type <std::uint8_t> field_attributes field_attribute;
field_attributes: %empty { $$ = 0; }
				| field_attributes field_attribute { $$ = $1 | $2; }
				;

field_attribute : "hex"			{ $$ = rez::AttrHex; }
				| "key"			{ $$ = rez::AttrKey; }
				| "unsigned"	{ $$ = rez::AttrUnsigned; }
				| "literal"		{ $$ = rez::AttrLiteral; }
				| "binary"		{ $$ = rez::AttrBinary; }
				;

%type <rez::FieldId> switch_definition;
switch_definition:
	"switch"
		{ world.beginSwitch(); }
	"{"
		switch_cases
	"}"
		{ $$ = world.endSwitch(@1); }
	;

switch_cases : %empty | switch_cases switch_case ;

switch_case : "case" case_tag ":"
	{
		world.beginCase();
	}
	field_definitions
	{
		world.endCase($2, @2);
	}
	;


value	: expression	{ $$ = $1; }
		| "{" resource_body "}"	{ $$ = world.compoundToExpr(world.addCompound($2), @1); }
		| string_expression { $$ = $1; }
		;

expression	: expression1	{ $$ = $1; }
			| expression "^" expression1	{ $$ = world.addBinaryExpr(rez::BinOp::Xor, $1, $3, @1); }
			;

expression1	: expression2	{ $$ = $1; }
			| expression1 "&" expression2	{ $$ = world.addBinaryExpr(rez::BinOp::And, $1, $3, @1); }
			;

expression2 : expression3	{ $$ = $1; }
			| expression2 "|" expression3	{ $$ = world.addBinaryExpr(rez::BinOp::Or, $1, $3, @1); }
			;

expression3 : expression3a	{ $$ = $1; }
			| expression3 "==" expression3a	{ $$ = world.addBinaryExpr(rez::BinOp::Eq, $1, $3, @1); }
			| expression3 "!=" expression3a	{ $$ = world.addBinaryExpr(rez::BinOp::Ne, $1, $3, @1); }
			;

expression3a : expression4	{ $$ = $1; }
			| expression3a "<" expression4	{ $$ = world.addBinaryExpr(rez::BinOp::Lt, $1, $3, @1); }
			| expression3a "<=" expression4	{ $$ = world.addBinaryExpr(rez::BinOp::Le, $1, $3, @1); }
			| expression3a ">" expression4	{ $$ = world.addBinaryExpr(rez::BinOp::Gt, $1, $3, @1); }
			| expression3a ">=" expression4	{ $$ = world.addBinaryExpr(rez::BinOp::Ge, $1, $3, @1); }
			;

expression4 : expression5	{ $$ = $1; }
			| expression4 ">>" expression5	{ $$ = world.addBinaryExpr(rez::BinOp::Shr, $1, $3, @1); }
			| expression4 "<<" expression5	{ $$ = world.addBinaryExpr(rez::BinOp::Shl, $1, $3, @1); }
			;

expression5 : expression6	{ $$ = $1; }
			| expression5 "+" expression6	{ $$ = world.addBinaryExpr(rez::BinOp::Add, $1, $3, @1); }
			| expression5 "-" expression6	{ $$ = world.addBinaryExpr(rez::BinOp::Sub, $1, $3, @1); }
			;

expression6 : expression7	{ $$ = $1; }
			| expression6 "*" expression7	{ $$ = world.addBinaryExpr(rez::BinOp::Mul, $1, $3, @1); }
			| expression6 "/" expression7	{ $$ = world.addBinaryExpr(rez::BinOp::Div, $1, $3, @1); }
			| expression6 "%" expression7	{ $$ = world.addBinaryExpr(rez::BinOp::Mod, $1, $3, @1); }
			;
expression7	: expression8		{ $$ = $1; }
			| "-" expression7	{ $$ = world.addUnaryExpr(rez::UnOp::Neg, $2, @1); }
			| "+" expression7	{ $$ = $2; }
			| "~" expression7	{ $$ = world.addUnaryExpr(rez::UnOp::Complement, $2, @1); }
			;

expression8	: INTLIT	{ $$ = world.addIntExpr($1, @1); }
			| CHARLIT	{ $$ = world.addIntExpr($1, @1); }

			|	identifier_expression	{ $$ = world.addIdentifierExpr($1); }
			| "(" expression ")"	{ $$ = $2; }

			| "$$countof" "(" identifier_expression ")"
				{ $$ = world.addCountOfExpr($3, @1); }
			| "$$arrayindex" "(" identifier_expression ")"
				{ $$ = world.addArrayIndexExpr($3, @1); }
			| "$$bitfield" "(" expression "," expression "," expression ")"
				{ $$ = world.addPeekExpr($3, $5, $7, @1); }
			| "$$word" "(" expression ")"
				{ $$ = world.addPeekExpr($3, world.addIntExpr(0, @1), world.addIntExpr(16, @1), @1); }
			| "$$byte" "(" expression ")"
				{ $$ = world.addPeekExpr($3, world.addIntExpr(0, @1), world.addIntExpr(8, @1), @1); }
			| "$$long" "(" expression ")"
				{ $$ = world.addPeekExpr($3, world.addIntExpr(0, @1), world.addIntExpr(32, @1), @1); }
			| "$$packedsize" "(" expression "," expression "," expression ")"
				{ $$ = world.addPackedSizeExpr($3, $5, $7, @1); }
			;

%type <std::string> identifier case_tag;
identifier : IDENTIFIER { $$ = $1; }
           | "read" { $$ = "read"; }
           | "include" { $$ = "include"; }
           | "change" { $$ = "change"; }
           | "delete" { $$ = "delete"; }
           | "long" { $$ = "long"; }
           ;

case_tag : identifier { $$ = $1; }
         | "type" { $$ = "type"; }
         | "resource" { $$ = "resource"; }
         | "data" { $$ = "data"; }
         | "array" { $$ = "array"; }
         | "switch" { $$ = "switch"; }
         | "case" { $$ = "case"; }
         | "as" { $$ = "as"; }
         | "fill" { $$ = "fill"; }
         | "align" { $$ = "align"; }
         | "hex" { $$ = "hex"; }
         | "key" { $$ = "key"; }
         | "wide" { $$ = "wide"; }
         | "literal" { $$ = "literal"; }
         | "unsigned" { $$ = "unsigned"; }
         | "binary" { $$ = "binary"; }
         | "boolean" { $$ = "boolean"; }
         | "bit" { $$ = "bit"; }
         | "nibble" { $$ = "nibble"; }
         | "byte" { $$ = "byte"; }
         | "char" { $$ = "char"; }
         | "word" { $$ = "word"; }
         | "integer" { $$ = "integer"; }
         | "longint" { $$ = "longint"; }
         | "pstring" { $$ = "pstring"; }
         | "wstring" { $$ = "wstring"; }
         | "cstring" { $$ = "cstring"; }
         | "string" { $$ = "string"; }
         | "point" { $$ = "point"; }
         | "rect" { $$ = "rect"; }
         | "bitstring" { $$ = "bitstring"; }
         ;

%type <rez::IdentifierRef> identifier_expression;
identifier_expression	: IDENTIFIER	{ $$ = rez::IdentifierRef{$1, {}, @1}; }
						| IDENTIFIER
							{ world.beginFunctionCall($1, @1); }
							"[" function_argument_list1 "]"
							{ $$ = world.endFunctionCall(); }
						;

function_argument_list : %empty | function_argument_list1 ;
function_argument_list1 : expression
							{ world.addFunctionArgument($expression); }
						| function_argument_list "," expression
							{ world.addFunctionArgument($expression); }
						;

%type <rez::ExprId> string_expression string_expression1;
string_expression	: string_expression1	{ $$ = $1; }
					| string_expression string_expression1
						{ $$ = world.addBinaryExpr(rez::BinOp::Concat, $1, $2, @1); }
					;

%type <std::string> stringlit;
stringlit	: STRINGLIT { $$ = $1; }
			| DOLLAR STRINGLIT { $$ = fromHex($2); }
			;

string_expression1	:	stringlit	{ $$ = world.addStringExpr($1, @1); }
					| "$$read" "(" string_expression ")"
						{ $$ = world.addReadExpr($3, @1); }
					;

resource	: "resource" res_spec "{" resource_body "}"
			{
				world.addResource($2, world.addCompound($4), @1);
			}
			;

%type <ResSpec> res_spec;
%type <ResSpec> resource_attributes;

res_spec : res_type "(" expression resource_attributes ")"
			{
				$$ = $4;
				$$.type() = $1;
				$$.id() = world.evaluateConstantInt($3, @1);
			}
			;

resource_attributes	: %empty { $$ = ResSpec(); }
					| resource_attributes "," IDENTIFIER
						{
							$$ = $1;
							if($IDENTIFIER == "changed")
								$$.attr() |= 2;
							else if($IDENTIFIER == "preload")
								$$.attr() |= 4;
							else if($IDENTIFIER == "protected")
								$$.attr() |= 8;
							else if($IDENTIFIER == "locked")
								$$.attr() |= 16;
							else if($IDENTIFIER == "purgeable")
								$$.attr() |= 32;
							else if($IDENTIFIER == "sysheap")
								$$.attr() |= 64;
							else if($IDENTIFIER == "unchanged")
								$$.attr() &= ~2;
							else if($IDENTIFIER == "nonpreload")
								$$.attr() &= ~4;
							else if($IDENTIFIER == "unprotected")
								$$.attr() &= ~8;
							else if($IDENTIFIER == "unlocked")
								$$.attr() &= ~16;
							else if($IDENTIFIER == "nonpurgeable")
								$$.attr() &= ~32;
							else if($IDENTIFIER == "appheap")
								$$.attr() &= ~64;
							else
								world.problem(Diagnostic(Diagnostic::error, "illegal attribute " + $IDENTIFIER, @1));
						}
					| resource_attributes "," string_expression
						{
							$$ = $1;
							$$.name() = world.evaluateConstantString($3, @1);
						}
					| resource_attributes "," INTLIT
						{
							$$ = $1;
							$$.attr() |= $INTLIT;
						}
					;


%type <DataCompoundBuilder> resource_body resource_items leading_delimiters;
resource_body	: %empty { $$ = std::make_shared<rez::DataCompound>(); }
				| resource_items { $$ = $1; }
				| leading_delimiters { $$ = $1; }
				| leading_delimiters resource_items
					{ $1->tokens.insert($1->tokens.end(), $2->tokens.begin(), $2->tokens.end()); $$ = $1; }
				;

leading_delimiters
				: "," { $$ = std::make_shared<rez::DataCompound>();
						$$->tokens.push_back(rez::DataToken{rez::DataTokenKind::Comma, {}}); }
				| ";" { $$ = std::make_shared<rez::DataCompound>();
						$$->tokens.push_back(rez::DataToken{rez::DataTokenKind::Semicolon, {}}); }
				| leading_delimiters "," { $$ = $1;
						$$->tokens.push_back(rez::DataToken{rez::DataTokenKind::Comma, {}}); }
				| leading_delimiters ";" { $$ = $1;
						$$->tokens.push_back(rez::DataToken{rez::DataTokenKind::Semicolon, {}}); }
				;

resource_items	: resource_item
					{ $$ = std::make_shared<rez::DataCompound>();
					  $$->tokens.push_back(rez::DataToken{rez::DataTokenKind::Item, $1}); }
				| resource_items "," { $$ = $1;
						$$->tokens.push_back(rez::DataToken{rez::DataTokenKind::Comma, {}}); }
				| resource_items ";" { $$ = $1;
						$$->tokens.push_back(rez::DataToken{rez::DataTokenKind::Semicolon, {}}); }
				| resource_items "," resource_item
					{ $$ = $1;
					  $$->tokens.push_back(rez::DataToken{rez::DataTokenKind::Comma, {}});
					  $$->tokens.push_back(rez::DataToken{rez::DataTokenKind::Item, $3}); }
				| resource_items ";" resource_item
					{ $$ = $1;
					  $$->tokens.push_back(rez::DataToken{rez::DataTokenKind::Semicolon, {}});
					  $$->tokens.push_back(rez::DataToken{rez::DataTokenKind::Item, $3}); }
				;

%type <rez::DataItem> resource_item;
resource_item	: expression
					{ $$ = rez::DataItem{rez::DataItemKind::Expr, $1, rez::noData, "", rez::noData, @1}; }
				| string_expression
					{ $$ = rez::DataItem{rez::DataItemKind::Expr, $1, rez::noData, "", rez::noData, @1}; }
				| "{" resource_body "}"
					{ $$ = rez::DataItem{rez::DataItemKind::Compound, rez::noExpr,
										 world.addCompound($resource_body), "", rez::noData, @1}; }
				|	case_tag "{" resource_body "}"
					{ $$ = rez::DataItem{rez::DataItemKind::Case, rez::noExpr, rez::noData,
										 $case_tag, world.addCompound($resource_body), @1}; }
				;


data	: "data" res_spec "{" string_expression "}"
			{
				world.addData($2, world.evaluateConstantString($4, @1), @1);
			}
		| "data" res_spec "{" "}"
			{
				world.addData($2, "", @1);
			}
		;

%%
