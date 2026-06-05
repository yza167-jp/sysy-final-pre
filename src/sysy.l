%option noyywrap
%option nounput
%option noinput

%{

#include <cstdlib>
#include <string>

#include "ast.h"
#include "sysy.tab.hpp"

using namespace std;

%}

/* 空白符 */
WhiteSpace    [ \t\n\r]*

/* 注释 */
LineComment   "//".*
BlockComment  "/*"([^*]|\*+[^*/])*\*+"/"

/* 标识符 */
Identifier    [a-zA-Z_][a-zA-Z0-9_]*

/* 整数字面量 */
Decimal       [1-9][0-9]*
Octal         0[0-7]*
Hexadecimal   0[xX][0-9a-fA-F]+

%%

{WhiteSpace}    { /* 忽略空白符 */ }
{LineComment}   { /* 忽略行注释 */ }
{BlockComment}  { /* 忽略块注释 */ }

"int"           { return INT; }
"return"        { return RETURN; }
"const"         { return CONST; }
"void"          { return VOID; }
"if"            { return IF; }
"else"          { return ELSE; }
"while"         { return WHILE; }
"break"         { return BREAK; }
"continue"      { return CONTINUE; }

{Identifier}    { yylval.str_val = new string(yytext); return IDENT; }

{Decimal}       { yylval.int_val = strtol(yytext, nullptr, 0); return INT_CONST; }
{Octal}         { yylval.int_val = strtol(yytext, nullptr, 0); return INT_CONST; }
{Hexadecimal}   { yylval.int_val = strtol(yytext, nullptr, 0); return INT_CONST; }

"<="            { return LE; }
">="            { return GE; }
"=="            { return EQ; }
"!="            { return NE; }
"&&"            { return AND; }
"||"            { return OR; }

.               { return yytext[0]; }

%%
