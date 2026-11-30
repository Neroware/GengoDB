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

#define MAKE_KEYWORD(token_name) \
    return gengodb::sparql::parser::make_##token_name(std::string(yytext),loc);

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

/* [164] PN_CHARS_BASE (ASCII letters; every non-ASCII byte stands in for the Unicode ranges) */
PN_CHARS_BASE   [A-Za-z\x80-\xFF]
/* [165] PN_CHARS_U */
PN_CHARS_U      ({PN_CHARS_BASE}|_)
/* [167] PN_CHARS */
PN_CHARS        ({PN_CHARS_U}|-|[0-9])
/* [168] PN_PREFIX */
PN_PREFIX       {PN_CHARS_BASE}(({PN_CHARS}|\.)*{PN_CHARS})?
/* [170]-[173] PLX, PERCENT, HEX, PN_LOCAL_ESC */
PLX             (%[0-9A-Fa-f]{2}|\\[_~.\-!$&'()*+,;=/?#@%])
/* [169] PN_LOCAL */
PN_LOCAL        ({PN_CHARS_U}|:|[0-9]|{PLX})(({PN_CHARS}|\.|:|{PLX})*({PN_CHARS}|:|{PLX}))?
/* [140] PNAME_NS, [141] PNAME_LN */
PNAME_NS        {PN_PREFIX}?:
PNAME_LN        {PNAME_NS}{PN_LOCAL}
/* [166] VARNAME (without the spec's extra Unicode combining ranges) */
VARNAME         ({PN_CHARS_U}|[0-9])({PN_CHARS_U}|[0-9])*
/* [139] IRIREF */
IRIREF          <[^<>"{}|^`\\\x00-\x20]*>
/* Any other word: not a token. Matched only to give a better error message than for a single character. */
WORD            [A-Za-z_][A-Za-z0-9_]*

%{
  // Code run each time a pattern is matched.
  #define YY_USER_ACTION loc.columns(yyleng);
%}

%x xdolq

%%
%{
  // A handy shortcut to the location held by the driver.
  gengodb::sparql::location& loc = drv.location;
  // Code run each time sparql_yylex is called.
  loc.step();
%}

[ \t\r\f]+          { loc.step(); }
\n+                 { loc.lines(yyleng); loc.step(); }
"#"[^\n]*           { loc.step(); /* [162] comment */ }

SELECT              { MAKE_KEYWORD(SELECT); }

<<EOF>>             return gengodb::sparql::parser::make_YYEOF(loc);

%%