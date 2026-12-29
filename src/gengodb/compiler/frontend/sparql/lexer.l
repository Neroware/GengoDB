%{ /* -*- C++ -*- */
// SPARQL 1.1 query scanner

// Terminals follow the SPARQL 1.1 Query grammar (§19.8, rules [139]-[173]). Differences to the SQL scanner:
//  - all flex symbols are prefixed `sparql_yy` (%option prefix), so both scanners can be linked into one binary;
//  - keywords are case-insensitive one by one via (?i:...) instead of %option caseless, because the keyword `a`
//    is case-sensitive;
//  - non-ASCII bytes are accepted as PN_CHARS_BASE (a byte-level approximation of the spec's Unicode ranges).

#include "gengodb/compiler/frontend/sparql/driver.h"
#include "gengodb/compiler/frontend/sparql/frontend_error.h"
#include <gengodb/compiler/frontend/sparql/generated/location.hh>

#include <cstdio>
#include <string>
#if defined __clang__
# define CLANG_VERSION (__clang_major__ * 100 + __clang_minor__)
#endif

// Clang and ICC like to pretend they are GCC.
#if defined __GNUC__ && !defined __clang__ && !defined __ICC
# define GCC_VERSION (__GNUC__ * 100 + __GNUC_MINOR__)
#endif

// Pacify warnings in yy_init_buffer (observed with Flex 2.6.4)
// and GCC 6.4.0, 7.3.0 with -O3.
#if defined GCC_VERSION && 600 <= GCC_VERSION
# pragma GCC diagnostic ignored "-Wnull-dereference"
#endif

// This example uses Flex's C back end, yet compiles it as C++.
// So expect warnings about C style casts and NULL.
#if defined CLANG_VERSION && 500 <= CLANG_VERSION
# pragma clang diagnostic ignored "-Wold-style-cast"
# pragma clang diagnostic ignored "-Wzero-as-null-pointer-constant"
#elif defined GCC_VERSION && 407 <= GCC_VERSION
# pragma GCC diagnostic ignored "-Wold-style-cast"
# pragma GCC diagnostic ignored "-Wzero-as-null-pointer-constant"
#endif

#define FLEX_VERSION (YY_FLEX_MAJOR_VERSION * 100 + YY_FLEX_MINOR_VERSION)

// Old versions of Flex (2.5.35) generate an incomplete documentation comment.
//
//  In file included from src/scan-code-c.c:3:
//  src/scan-code.c:2198:21: error: empty paragraph passed to '@param' command
//        [-Werror,-Wdocumentation]
//   * @param line_number
//     ~~~~~~~~~~~~~~~~~^
//  1 error generated.
#if FLEX_VERSION < 206 && defined CLANG_VERSION
# pragma clang diagnostic ignored "-Wdocumentation"
#endif

// Old versions of Flex (2.5.35) use 'register'.  Warnings introduced in
// GCC 7 and Clang 6.
#if FLEX_VERSION < 206
# if defined CLANG_VERSION && 600 <= CLANG_VERSION
#  pragma clang diagnostic ignored "-Wdeprecated-register"
# elif defined GCC_VERSION && 700 <= GCC_VERSION
#  pragma GCC diagnostic ignored "-Wregister"
# endif
#endif

#if FLEX_VERSION < 206
# if defined CLANG_VERSION
#  pragma clang diagnostic ignored "-Wconversion"
#  pragma clang diagnostic ignored "-Wdocumentation"
#  pragma clang diagnostic ignored "-Wshorten-64-to-32"
#  pragma clang diagnostic ignored "-Wsign-conversion"
# elif defined GCC_VERSION
#  pragma GCC diagnostic ignored "-Wconversion"
#  pragma GCC diagnostic ignored "-Wsign-conversion"
# endif
#endif

// Flex 2.6.4, GCC 9
// warning: useless cast to type 'int' [-Wuseless-cast]
// 1361 |   YY_CURRENT_BUFFER_LVALUE->yy_buf_size = (int) (new_size - 2);
//      |                                                 ^
#if defined GCC_VERSION && 900 <= GCC_VERSION
# pragma GCC diagnostic ignored "-Wuseless-cast"
#endif


#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstdint>
#include <cstring>
#include <iostream>

#define MAKE_KEYWORD(token_name) \
    return gengodb::sparql::parser::make_##token_name(std::string(yytext),loc);

// Lexical errors release the scanner buffer first, like parser::error does for grammar errors.
#define LEXER_ERROR(message) \
    do { drv.scanEnd(); throw gengodb::sparql::SparqlSyntaxError((message), loc); } while (false)

namespace {
// PN_LOCAL_ESC ([173]): '\' followed by a reserved character stands for that character.
std::string unescapeLocalName(const char* text, size_t length) {
   std::string result;
   result.reserve(length);
   for (size_t i = 0; i < length; ++i) {
      if (text[i] == '\\' && i + 1 < length) ++i;
      result += text[i];
   }
   return result;
}

void appendUtf8(std::string& result, uint32_t codePoint) {
   if (codePoint < 0x80) {
      result += static_cast<char>(codePoint);
   } else if (codePoint < 0x800) {
      result += static_cast<char>(0xC0 | (codePoint >> 6));
      result += static_cast<char>(0x80 | (codePoint & 0x3F));
   } else if (codePoint < 0x10000) {
      result += static_cast<char>(0xE0 | (codePoint >> 12));
      result += static_cast<char>(0x80 | ((codePoint >> 6) & 0x3F));
      result += static_cast<char>(0x80 | (codePoint & 0x3F));
   } else {
      result += static_cast<char>(0xF0 | (codePoint >> 18));
      result += static_cast<char>(0x80 | ((codePoint >> 12) & 0x3F));
      result += static_cast<char>(0x80 | ((codePoint >> 6) & 0x3F));
      result += static_cast<char>(0x80 | (codePoint & 0x3F));
   }
}

// [135] String: strips the quotes (1 or 3 characters) and decodes ECHAR ([160]) and UCHAR escapes.
// The scanner patterns guarantee that every '\' starts a valid escape sequence.
std::string decodeString(const char* text, size_t length, size_t quoteLength) {
   std::string result;
   const char* current = text + quoteLength;
   const char* end = text + length - quoteLength;
   while (current < end) {
      if (*current != '\\') {
         result += *current++;
         continue;
      }
      char escaped = current[1];
      current += 2;
      switch (escaped) {
         case 't': result += '\t'; break;
         case 'b': result += '\b'; break;
         case 'n': result += '\n'; break;
         case 'r': result += '\r'; break;
         case 'f': result += '\f'; break;
         case 'u':
         case 'U': {
            size_t digits = escaped == 'u' ? 4 : 8;
            appendUtf8(result, static_cast<uint32_t>(std::stoul(std::string(current, digits), nullptr, 16)));
            current += digits;
            break;
         }
         default: result += escaped; break; // '"', '\'', '\\'
      }
   }
   return result;
}

// For tokens that may span lines (long strings, `[ ]`): recompute the end of the location,
// since YY_USER_ACTION only advanced the column.
void spanLines(gengodb::sparql::location& loc, const char* text, size_t length) {
   loc.end = loc.begin;
   for (size_t i = 0; i < length; ++i) {
      if (text[i] == '\n') {
         loc.end.lines(1);
      } else {
         loc.end.columns(1);
      }
   }
}

std::string toUpper(const char* text, size_t length) {
   std::string result(text, length);
   std::transform(result.begin(), result.end(), result.begin(), [](unsigned char c) { return std::toupper(c); });
   return result;
}

std::string describeChar(char c) {
   auto byte = static_cast<unsigned char>(c);
   if (byte >= 0x21 && byte < 0x7f) return "'" + std::string(1, c) + "'";
   char buffer[8];
   std::snprintf(buffer, sizeof(buffer), "0x%02X", byte);
   return buffer;
}
} // namespace
%}

%option noyywrap nounput noinput batch debug 8bit nodefault
%option prefix="sparql_yy"

/* [164] pn_chars_base (ASCII letters; every non-ASCII byte stands in for the Unicode ranges) */
pn_chars_base   [A-Za-z\x80-\xFF]
/* [165] pn_chars_u */
pn_chars_u      ({pn_chars_base}|_)
/* [167] pn_chars */
pn_chars        ({pn_chars_u}|-|[0-9])
/* [168] pn_prefix */
pn_prefix       {pn_chars_base}(({pn_chars}|\.)*{pn_chars})?
/* [170]-[173] plx, percent, hex, pn_local_esc */
plx             (%[0-9A-Fa-f]{2}|\\[_~.\-!$&'()*+,;=/?#@%])
/* [169] pn_local */
pn_local        ({pn_chars_u}|:|[0-9]|{plx})(({pn_chars}|\.|:|{plx})*({pn_chars}|:|{plx}))?
/* [140] pname_ns, [141] pname_ln */
pname_ns        {pn_prefix}?:
pname_ln        {pname_ns}{pn_local}
/* [142] blank_node_label */
blank_node_label _:({pn_chars_u}|[0-9])(({pn_chars}|\.)*{pn_chars})?
/* [166] varname (without the spec's extra Unicode combining ranges) */
varname         ({pn_chars_u}|[0-9])({pn_chars_u}|[0-9])*
/* [139] iriref */
iriref          <[^<>"{}|^`\\\x00-\x20]*>
/* [145] langtag */
langtag         @[a-zA-Z]+(-[a-zA-Z0-9]+)*

/* [146]-[154] integer, decimal, double and their signed forms; [155] exponent */
integer         [0-9]+
decimal         [0-9]*\.[0-9]+
exponent        [eE][+-]?[0-9]+
double          ([0-9]+\.[0-9]*{exponent}|\.[0-9]+{exponent}|[0-9]+{exponent})

/* [160] echar and the UCHAR escapes are case-sensitive even under %option caseless */
echar           (?-i:\\[tbnrf"'\\])
uchar           (?-i:\\u[0-9A-Fa-f]{4}|\\U[0-9A-Fa-f]{8})
/* [156] string_literal1, [157] string_literal2, [158] string_literal_long1, [159] string_literal_long2 */
string_literal1         '([^'\\\n\r]|{echar}|{uchar})*'
string_literal2         \"([^\"\\\n\r]|{echar}|{uchar})*\"
string_literal_long1    '''(('|'')?([^'\\]|{echar}|{uchar}))*'''
string_literal_long2    \"\"\"((\"|\"\")?([^\"\\]|{echar}|{uchar}))*\"\"\"

/* [162] ws, [163] anon */
ws              [ \t\r\n]
anon            \[{ws}*\]

/* [121] BuiltInCall function names (EXISTS and NOT EXISTS excluded) */
builtin         STR|LANG|LANGMATCHES|DATATYPE|BOUND|IRI|URI|BNODE|RAND|ABS|CEIL|FLOOR|ROUND|CONCAT|STRLEN|UCASE|LCASE|ENCODE_FOR_URI|CONTAINS|STRSTARTS|STRENDS|STRBEFORE|STRAFTER|YEAR|MONTH|DAY|HOURS|MINUTES|SECONDS|TIMEZONE|TZ|NOW|UUID|STRUUID|MD5|SHA1|SHA256|SHA384|SHA512|COALESCE|IF|STRLANG|STRDT|SAMETERM|ISIRI|ISURI|ISBLANK|ISLITERAL|ISNUMERIC|REGEX|SUBSTR|REPLACE

/* Any other word: not a token. Matched only to give a better error message than for a single character. */
word            [A-Za-z_][A-Za-z0-9_]*

%{
  // Code run each time a pattern is matched.
  #define YY_USER_ACTION loc.columns(yyleng);
%}

/* Keywords are case-insensitive (like in LingoDB's SQL scanner), except for 'a', see below. */
%option caseless
%%
%{
  // A handy shortcut to the location held by the driver.
  gengodb::sparql::location& loc = drv.location;
  // Code run each time sparql_yylex is called.
  loc.step();
%}

[ \t\r\f]+              { loc.step(); }
\n+                     { loc.lines(yyleng); loc.step(); }
"#"[^\n]*               { loc.step(); /* [162] comment */ }

"{"                     { return gengodb::sparql::parser::make_LBRACE(loc); }
"}"                     { return gengodb::sparql::parser::make_RBRACE(loc); }
"("                     { return gengodb::sparql::parser::make_LP(loc); }
")"                     { return gengodb::sparql::parser::make_RP(loc); }
"."                     { return gengodb::sparql::parser::make_DOT(loc); }
","                     { return gengodb::sparql::parser::make_COMMA(loc); }
";"                     { return gengodb::sparql::parser::make_SEMICOLON(loc); }
"*"                     { return gengodb::sparql::parser::make_STAR(loc); }
"/"                     { return gengodb::sparql::parser::make_SLASH(loc); }
"+"                     { return gengodb::sparql::parser::make_PLUS(loc); }
"-"                     { return gengodb::sparql::parser::make_MINUS(loc); }
"|"                     { return gengodb::sparql::parser::make_PIPE(loc); }
"^"                     { return gengodb::sparql::parser::make_CARET(loc); }
"^^"                    { return gengodb::sparql::parser::make_DOUBLE_CARET(loc); }
"?"                     { return gengodb::sparql::parser::make_QUESTION(loc); }
"!"                     { return gengodb::sparql::parser::make_BANG(loc); }
"="                     { return gengodb::sparql::parser::make_EQUAL(loc); }
"!="                    { return gengodb::sparql::parser::make_NOT_EQUAL(loc); }
"<"                     { return gengodb::sparql::parser::make_LESS(loc); }
"<="                    { return gengodb::sparql::parser::make_LESS_EQUAL(loc); }
">"                     { return gengodb::sparql::parser::make_GREATER(loc); }
">="                    { return gengodb::sparql::parser::make_GREATER_EQUAL(loc); }
"&&"                    { return gengodb::sparql::parser::make_AND_AND(loc); }
"||"                    { return gengodb::sparql::parser::make_OR_OR(loc); }

 /* The keyword 'a' (rdf:type) is the only case-sensitive keyword. */
(?-i:a)                 { MAKE_KEYWORD(A); }
SELECT                  { MAKE_KEYWORD(SELECT); }
WHERE                   { MAKE_KEYWORD(WHERE); }
PREFIX                  { MAKE_KEYWORD(PREFIX); }
BASE                    { MAKE_KEYWORD(BASE); }
DISTINCT                { MAKE_KEYWORD(DISTINCT); }
REDUCED                 { MAKE_KEYWORD(REDUCED); }
AS                      { MAKE_KEYWORD(AS); }
FROM                    { MAKE_KEYWORD(FROM); }
NAMED                   { MAKE_KEYWORD(NAMED); }
DESCRIBE                { MAKE_KEYWORD(DESCRIBE); }
ASK                     { MAKE_KEYWORD(ASK); }
OPTIONAL                { MAKE_KEYWORD(OPTIONAL); }
UNION                   { MAKE_KEYWORD(UNION); }
GRAPH                   { MAKE_KEYWORD(GRAPH); }
FILTER                  { MAKE_KEYWORD(FILTER); }
BIND                    { MAKE_KEYWORD(BIND); }
TRUTH                   { MAKE_KEYWORD(TRUTH); }
OF                      { MAKE_KEYWORD(OF); }
HEDGED                  { MAKE_KEYWORD(HEDGED); }
VERY                    { MAKE_KEYWORD(VERY); }
EXTREMELY               { MAKE_KEYWORD(EXTREMELY); }
MORE_OR_LESS            { MAKE_KEYWORD(MORE_OR_LESS); }
NOT                     { MAKE_KEYWORD(NOT); }
FUZZY_TNORM             { MAKE_KEYWORD(FUZZY_TNORM); }
GROUP                   { MAKE_KEYWORD(GROUP); }
BY                      { MAKE_KEYWORD(BY); }
HAVING                  { MAKE_KEYWORD(HAVING); }
ORDER                   { MAKE_KEYWORD(ORDER); }
ASC                     { MAKE_KEYWORD(ASC); }
DESC                    { MAKE_KEYWORD(DESC); }
LIMIT                   { MAKE_KEYWORD(LIMIT); }
OFFSET                  { MAKE_KEYWORD(OFFSET); }
TRUE                    { MAKE_KEYWORD(TRUE); }
FALSE                   { MAKE_KEYWORD(FALSE); }
COUNT                   { MAKE_KEYWORD(COUNT); }
SUM                     { MAKE_KEYWORD(SUM); }
MIN                     { MAKE_KEYWORD(MIN); }
MAX                     { MAKE_KEYWORD(MAX); }
AVG                     { MAKE_KEYWORD(AVG); }
SAMPLE                  { MAKE_KEYWORD(SAMPLE); }
GROUP_CONCAT            { MAKE_KEYWORD(GROUP_CONCAT); }
SEPARATOR               { MAKE_KEYWORD(SEPARATOR); }
{builtin}               { return gengodb::sparql::parser::make_BUILTIN(toUpper(yytext, yyleng), loc); }

{iriref}                { return gengodb::sparql::parser::make_IRIREF(std::string(yytext + 1, yyleng - 2), loc); }
{pname_ln}              { return gengodb::sparql::parser::make_PNAME_LN(unescapeLocalName(yytext, yyleng), loc); }
{pname_ns}              { return gengodb::sparql::parser::make_PNAME_NS(std::string(yytext, yyleng - 1), loc); }
{blank_node_label}      { return gengodb::sparql::parser::make_BLANK_NODE_LABEL(std::string(yytext + 2, yyleng - 2), loc); }
{anon}                  { spanLines(loc, yytext, yyleng); return gengodb::sparql::parser::make_ANON(loc); }
[?$]{varname}           { return gengodb::sparql::parser::make_VAR(std::string(yytext + 1, yyleng - 1), loc); }
{langtag}               { return gengodb::sparql::parser::make_LANGTAG(std::string(yytext + 1, yyleng - 1), loc); }

{string_literal1}       { return gengodb::sparql::parser::make_STRING_LITERAL(decodeString(yytext, yyleng, 1), loc); }
{string_literal2}       { return gengodb::sparql::parser::make_STRING_LITERAL(decodeString(yytext, yyleng, 1), loc); }
{string_literal_long1}  { spanLines(loc, yytext, yyleng); return gengodb::sparql::parser::make_STRING_LITERAL(decodeString(yytext, yyleng, 3), loc); }
{string_literal_long2}  { spanLines(loc, yytext, yyleng); return gengodb::sparql::parser::make_STRING_LITERAL(decodeString(yytext, yyleng, 3), loc); }

{integer}               { return gengodb::sparql::parser::make_INTEGER(std::string(yytext, yyleng), loc); }
{decimal}               { return gengodb::sparql::parser::make_DECIMAL(std::string(yytext, yyleng), loc); }
{double}                { return gengodb::sparql::parser::make_DOUBLE(std::string(yytext, yyleng), loc); }
"+"{integer}            { return gengodb::sparql::parser::make_INTEGER_POSITIVE(std::string(yytext, yyleng), loc); }
"+"{decimal}            { return gengodb::sparql::parser::make_DECIMAL_POSITIVE(std::string(yytext, yyleng), loc); }
"+"{double}             { return gengodb::sparql::parser::make_DOUBLE_POSITIVE(std::string(yytext, yyleng), loc); }
"-"{integer}            { return gengodb::sparql::parser::make_INTEGER_NEGATIVE(std::string(yytext, yyleng), loc); }
"-"{decimal}            { return gengodb::sparql::parser::make_DECIMAL_NEGATIVE(std::string(yytext, yyleng), loc); }
"-"{double}             { return gengodb::sparql::parser::make_DOUBLE_NEGATIVE(std::string(yytext, yyleng), loc); }

{word}                  {
                          std::string word(yytext, yyleng);
                          std::string hint = word == "A" ? " (the keyword 'a' is case-sensitive)" : "";
                          LEXER_ERROR("unknown keyword '" + word + "'" + hint);
                        }
.                       { LEXER_ERROR("invalid character " + describeChar(yytext[0])); }

<<EOF>>                 return gengodb::sparql::parser::make_YYEOF(loc);

%%

void
gengodb::sparql::SparqlDriver::scanBegin (bool isFile)
{
  yy_flex_debug = traceScanning;
  if (file.empty () || file == "-")
    yyin = stdin;
  if(!isFile) {
     const char* sparql = file.c_str();
     YY_BUFFER_STATE buffer = yy_scan_string(sparql);
     yy_switch_to_buffer(buffer);
  }
  else if (!(yyin = fopen (file.c_str (), "r")))
    {
      std::cerr << "cannot open " << file << ": " << strerror (errno) << '\n';
      exit (EXIT_FAILURE);
    }
}

void
gengodb::sparql::SparqlDriver::scanEnd ()
{
  if (YY_CURRENT_BUFFER) {
      yy_delete_buffer(YY_CURRENT_BUFFER);
   }
   if (yyin && yyin != stdin) {
      fclose (yyin);
   }
}