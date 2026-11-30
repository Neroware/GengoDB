// SPARQL 1.1 query grammar
//
// Nonterminals are named after the rules of the SPARQL 1.1 Query grammar (§19.8,
// https://www.w3.org/TR/sparql11-query/#sparqlGrammar); the rule number is given in brackets.
// The parser builds a purely syntactic AST: prefixed names stay unexpanded, nothing is checked semantically.
//
// All generated symbols are isolated from the SQL parser: namespace gengodb::sparql, class SparqlParser,
// location file location.hh, scanner function sparql_yylex.

%skeleton "lalr1.cc"
%require "3.8.2"

%define api.token.raw
%define api.namespace    { gengodb::sparql }
%define api.token.constructor
%define api.value.type variant

%code requires {
  #include <memory>
  #include <string>
  #include <vector>

  #include "gengodb/compiler/frontend/sparql/ast/graph_pattern.h"
  #include "gengodb/compiler/frontend/sparql/ast/query_node.h"
  #include "gengodb/compiler/frontend/sparql/ast/term.h"

  namespace gengodb::sparql {
  class SparqlDriver;
  } // namespace gengodb::sparql
}

// The parsing context.
%param { gengodb::sparql::SparqlDriver& drv }

%define parse.trace
%define parse.error detailed
%define parse.lac full
%locations
%code {
  #include "gengodb/compiler/frontend/sparql/driver.h"
  #include "gengodb/compiler/frontend/sparql/frontend_error.h"

  #define yylex sparql_yylex
  #define mkNode drv.nf.node
}

%define api.token.prefix {TOK_}
// Terminals ([139]-[173]). The lexer strips the syntax around values (see lexer.l).
%token <std::string> IRIREF   "IRI"            // <...>, value without the angle brackets
%token <std::string> PNAME_NS "prefix"         // ex: , value without the colon
%token <std::string> PNAME_LN "prefixed name"  // ex:local, value as written (PN_LOCAL escapes removed)
%token <std::string> VAR      "variable"       // ?x / $x, value without the sigil
%token LBRACE "{"
%token RBRACE "}"
%token DOT    "."
%token STAR   "*"

%token <std::string> A SELECT WHERE PREFIX

%start query_unit

%%
query_unit:
    %empty
;
%%

void
gengodb::sparql::parser::error (const location_type& l, const std::string& m)
{
  drv.scanEnd();
  throw gengodb::sparql::SparqlSyntaxError(m, l);
}