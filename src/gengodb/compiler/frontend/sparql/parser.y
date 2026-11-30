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

%type <std::shared_ptr<ast::SelectQuery>> query select_query select_clause
%type <std::shared_ptr<ast::Prologue>> prologue
%type <std::shared_ptr<ast::PrefixDecl>> prefix_decl
%type <std::vector<std::shared_ptr<ast::Variable>>> var_list
%type <std::shared_ptr<ast::GroupGraphPattern>> where_clause group_graph_pattern
%type <std::shared_ptr<ast::TriplesBlock>> triples_block
%type <std::shared_ptr<ast::TriplePattern>> triples_same_subject
%type <std::shared_ptr<ast::Term>> var_or_term var_or_iri verb iri prefixed_name
%type <std::shared_ptr<ast::Variable>> var

%token <std::string> A SELECT WHERE PREFIX

%start query_unit

%%
// [1] QueryUnit ::= Query
query_unit:
    query
    {
        drv.result = $1;
    }
    ;

// [2] Query ::= Prologue ( SelectQuery | ConstructQuery | DescribeQuery | AskQuery ) ValuesClause
query:
    prologue select_query
    {
        $$ = std::move($2);
        $$->prologue = std::move($1);
        $$->loc = @$;
    }
    ;

// [4] Prologue ::= ( BaseDecl | PrefixDecl )*
prologue:
    %empty
    {
        $$ = mkNode<ast::Prologue>(@$);
    }
    | prologue prefix_decl
    {
        $$ = std::move($1);
        $$->prefixDecls.push_back(std::move($2));
        $$->loc = @$;
    }
    ;

// [6] PrefixDecl ::= 'PREFIX' PNAME_NS IRIREF
prefix_decl:
    PREFIX PNAME_NS IRIREF
    {
        $$ = mkNode<ast::PrefixDecl>(@$, std::move($2), std::move($3));
    }
    ;

// [7] SelectQuery ::= SelectClause DatasetClause* WhereClause SolutionModifier
select_query:
    select_clause where_clause
    {
        $$ = std::move($1);
        $$->where = std::move($2);
        $$->loc = @$;
    }
    ;

// [9] SelectClause ::= 'SELECT' ( 'DISTINCT' | 'REDUCED' )? ( ( Var | ( '(' Expression 'AS' Var ')' ) )+ | '*' )
select_clause:
    SELECT STAR
    {
        $$ = mkNode<ast::SelectQuery>(@$);
        $$->selectAll = true;
    }
    | SELECT var_list
    {
        $$ = mkNode<ast::SelectQuery>(@$);
        $$->projection = std::move($2);
    }
    ;

var_list:
    var
    {
        $$.push_back(std::move($1));
    }
    | var_list var
    {
        $$ = std::move($1);
        $$.push_back(std::move($2));
    }
    ;

// [17] WhereClause ::= 'WHERE'? GroupGraphPattern
where_clause:
    WHERE group_graph_pattern
    {
        $$ = std::move($2);
    }
    | group_graph_pattern
    {
        $$ = std::move($1);
    }
    ;

// [53] GroupGraphPattern ::= '{' ( SubSelect | GroupGraphPatternSub ) '}'
// [54] GroupGraphPatternSub ::= TriplesBlock? ( GraphPatternNotTriples '.'? TriplesBlock? )*
// For now the group holds at most one TriplesBlock, optionally followed by a final '.'.
group_graph_pattern:
    LBRACE RBRACE
    {
        $$ = mkNode<ast::GroupGraphPattern>(@$);
    }
    | LBRACE triples_block RBRACE
    {
        $$ = mkNode<ast::GroupGraphPattern>(@$);
        $$->elements.push_back(std::move($2));
    }
    | LBRACE triples_block DOT RBRACE
    {
        $$ = mkNode<ast::GroupGraphPattern>(@$);
        $$->elements.push_back(std::move($2));
    }
    ;

// [55] TriplesBlock ::= TriplesSameSubjectPath ( '.' TriplesBlock? )?
// Written left-recursively; the optional final '.' is handled in group_graph_pattern.
triples_block:
    triples_same_subject
    {
        $$ = mkNode<ast::TriplesBlock>(@$);
        $$->triples.push_back(std::move($1));
    }
    | triples_block DOT triples_same_subject
    {
        $$ = std::move($1);
        $$->triples.push_back(std::move($3));
        $$->loc = @$;
    }
    ;

// [75] TriplesSameSubject ::= VarOrTerm PropertyListNotEmpty | TriplesNode PropertyList
// Subset: exactly one predicate and one object (no ';' and ',' lists yet).
triples_same_subject:
    var_or_term verb var_or_term
    {
        $$ = mkNode<ast::TriplePattern>(@$, std::move($1), std::move($2), std::move($3));
    }
    ;

// [78] Verb ::= VarOrIri | 'a'
verb:
    var_or_iri
    {
        $$ = std::move($1);
    }
    | A
    {
        $$ = mkNode<ast::Iri>(@$, std::string(ast::kRdfTypeIri));
    }
    ;

// [106] VarOrTerm ::= Var | GraphTerm   (GraphTerm subset: iri)
var_or_term:
    var
    {
        $$ = std::move($1);
    }
    | iri
    {
        $$ = std::move($1);
    }
    ;

// [107] VarOrIri ::= Var | iri
var_or_iri:
    var
    {
        $$ = std::move($1);
    }
    | iri
    {
        $$ = std::move($1);
    }
    ;

// [108] Var ::= VAR1 | VAR2
var:
    VAR
    {
        $$ = mkNode<ast::Variable>(@$, std::move($1));
    }
    ;

// [136] iri ::= IRIREF | PrefixedName
iri:
    IRIREF
    {
        $$ = mkNode<ast::Iri>(@$, std::move($1));
    }
    | prefixed_name
    {
        $$ = std::move($1);
    }
    ;

// [137] PrefixedName ::= PNAME_LN | PNAME_NS
prefixed_name:
    PNAME_LN
    {
        // PN_PREFIX cannot contain ':', so the first colon separates prefix and local part.
        auto colon = $1.find(':');
        $$ = mkNode<ast::PrefixedName>(@$, $1.substr(0, colon), $1.substr(colon + 1));
    }
    | PNAME_NS
    {
        $$ = mkNode<ast::PrefixedName>(@$, std::move($1), std::string());
    }
    ;
%%

void
gengodb::sparql::parser::error (const location_type& l, const std::string& m)
{
  drv.scanEnd();
  throw gengodb::sparql::SparqlSyntaxError(m, l);
}