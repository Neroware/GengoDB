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
  #include <cstdint>
  #include <memory>
  #include <optional>
  #include <string>
  #include <utility>
  #include <vector>

  #include "gengodb/compiler/frontend/sparql/ast/expression.h"
  #include "gengodb/compiler/frontend/sparql/ast/graph_pattern.h"
  #include "gengodb/compiler/frontend/sparql/ast/property_path.h"
  #include "gengodb/compiler/frontend/sparql/ast/query_node.h"
  #include "gengodb/compiler/frontend/sparql/ast/solution_modifier.h"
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

  namespace {
  using namespace gengodb::sparql;

  // Builds one triple of a property list; the subject is filled in by triples_same_subject_path.
  // A path that is a single predicate (iri, 'a' or a variable) becomes the triple's predicate.
  std::shared_ptr<ast::TriplePattern> makeTriple(SparqlDriver& drv, const location& loc, const std::shared_ptr<ast::PropertyPath>& verb, std::shared_ptr<ast::Term> object) {
     if (verb->pathType == ast::PathType::PREDICATE) {
        return mkNode<ast::TriplePattern>(loc, nullptr, verb->predicate, nullptr, std::move(object));
     }
     return mkNode<ast::TriplePattern>(loc, nullptr, nullptr, verb, std::move(object));
  }

  // Left-recursive n-ary path rules: `a | b | c` becomes one ALTERNATIVE node with three children.
  std::shared_ptr<ast::PropertyPath> appendPath(SparqlDriver& drv, const location& loc, ast::PathType type, std::shared_ptr<ast::PropertyPath> left, std::shared_ptr<ast::PropertyPath> right) {
     if (left->pathType == type) {
        left->children.push_back(std::move(right));
        left->loc = loc;
        return left;
     }
     return mkNode<ast::PropertyPath>(loc, type, std::vector<std::shared_ptr<ast::PropertyPath>>{std::move(left), std::move(right)});
  }

  // Left-recursive n-ary conjunctions: `a && b && c` becomes one CONJUNCTION_AND node with three children.
  std::shared_ptr<ast::Expression> appendConjunction(SparqlDriver& drv, const location& loc, ast::ExpressionType type, std::shared_ptr<ast::Expression> left, std::shared_ptr<ast::Expression> right) {
     if (left->exprClass == ast::ExpressionClass::CONJUNCTION && left->type == type) {
        std::static_pointer_cast<ast::ConjunctionExpression>(left)->children.push_back(std::move(right));
        left->loc = loc;
        return left;
     }
     return mkNode<ast::ConjunctionExpression>(loc, type, std::vector<std::shared_ptr<ast::Expression>>{std::move(left), std::move(right)});
  }

  std::shared_ptr<ast::Expression> makeBinaryOperator(SparqlDriver& drv, const location& loc, ast::ExpressionType type, std::shared_ptr<ast::Expression> left, std::shared_ptr<ast::Expression> right) {
     return mkNode<ast::OperatorExpression>(loc, type, std::vector<std::shared_ptr<ast::Expression>>{std::move(left), std::move(right)});
  }
  } // namespace
}

%define api.token.prefix {TOK_}
// Terminals ([139]-[173]). The lexer strips the syntax around values (see lexer.l).
%token <std::string> IRIREF             "IRI"                // <...>, value without the angle brackets
%token <std::string> PNAME_NS           "prefix"             // ex: , value without the colon
%token <std::string> PNAME_LN           "prefixed name"      // ex:local, value as written (PN_LOCAL escapes removed)
%token <std::string> BLANK_NODE_LABEL   "blank node"         // _:b, value without '_:'
%token <std::string> VAR                "variable"           // ?x / $x, value without the sigil
%token <std::string> LANGTAG            "language tag"       // @en, value without '@'
%token <std::string> STRING_LITERAL     "string"             // all four quote styles, value decoded
%token <std::string> INTEGER            "integer"
%token <std::string> DECIMAL            "decimal"
%token <std::string> DOUBLE             "double"
%token <std::string> INTEGER_POSITIVE   "positive integer"   // +1 (a sign directly before the number)
%token <std::string> DECIMAL_POSITIVE   "positive decimal"
%token <std::string> DOUBLE_POSITIVE    "positive double"
%token <std::string> INTEGER_NEGATIVE   "negative integer"   // -1
%token <std::string> DECIMAL_NEGATIVE   "negative decimal"
%token <std::string> DOUBLE_NEGATIVE    "negative double"
%token <std::string> BUILTIN            "builtin function"   // STR, LANG, BOUND, ... ([121]); value in upper case
%token               ANON               "[]"

%token LBRACE          "{"
%token RBRACE          "}"
%token LP              "("
%token RP              ")"
%token DOT             "."
%token COMMA           ","
%token SEMICOLON       ";"
%token STAR            "*"
%token SLASH           "/"
%token PLUS            "+"
%token MINUS           "-"
%token PIPE            "|"
%token CARET           "^"
%token DOUBLE_CARET    "^^"
%token QUESTION        "?"
%token BANG            "!"
%token EQUAL           "="
%token NOT_EQUAL       "!="
%token LESS            "<"
%token LESS_EQUAL      "<="
%token GREATER         ">"
%token GREATER_EQUAL   ">="
%token AND_AND         "&&"
%token OR_OR           "||"

%token <std::string> A SELECT WHERE PREFIX BASE DISTINCT REDUCED AS FROM NAMED DESCRIBE ASK
%token <std::string> OPTIONAL UNION GRAPH FILTER BIND
%token <std::string> TRUTH OF HEDGED VERY EXTREMELY MORE_OR_LESS NOT FUZZY_TNORM
%token <std::string> GROUP BY HAVING ORDER ASC DESC LIMIT OFFSET
%token <std::string> TRUE FALSE
%token <std::string> COUNT SUM MIN MAX AVG SAMPLE GROUP_CONCAT SEPARATOR

%type <std::shared_ptr<ast::QueryNode>> query
%type <std::shared_ptr<ast::Prologue>> prologue
%type <std::shared_ptr<ast::BaseDecl>> base_decl
%type <std::shared_ptr<ast::PrefixDecl>> prefix_decl
%type <std::shared_ptr<ast::SelectQuery>> select_query select_clause
%type <ast::SelectModifier> select_modifier_opt
%type <std::vector<std::shared_ptr<ast::ProjectionItem>>> projection_item_list
%type <std::shared_ptr<ast::ProjectionItem>> projection_item
%type <std::shared_ptr<ast::DescribeQuery>> describe_query describe_clause
%type <std::shared_ptr<ast::AskQuery>> ask_query
%type <std::vector<std::shared_ptr<ast::Term>>> var_or_iri_list
%type <std::vector<std::shared_ptr<ast::DatasetClause>>> dataset_clause_list
%type <std::shared_ptr<ast::DatasetClause>> dataset_clause
%type <std::shared_ptr<ast::GroupGraphPattern>> where_clause where_clause_opt group_graph_pattern group_graph_pattern_sub

%type <std::shared_ptr<ast::SolutionModifier>> solution_modifier
%type <std::vector<std::shared_ptr<ast::GroupCondition>>> group_clause_opt group_condition_list
%type <std::shared_ptr<ast::GroupCondition>> group_condition
%type <std::vector<std::shared_ptr<ast::Expression>>> having_clause_opt having_condition_list
%type <std::vector<std::shared_ptr<ast::OrderCondition>>> order_clause_opt order_condition_list
%type <std::shared_ptr<ast::OrderCondition>> order_condition
%type <std::pair<std::optional<uint64_t>, std::optional<uint64_t>>> limit_offset_clauses_opt
%type <uint64_t> limit_clause offset_clause

%type <std::shared_ptr<ast::TriplesBlock>> triples_block triples_block_opt
%type <std::shared_ptr<ast::GraphPattern>> graph_pattern_not_triples group_or_union_graph_pattern optional_graph_pattern graph_graph_pattern truth_graph_pattern filter bind
%type <std::shared_ptr<ast::Term>> truth_target_opt
%type <std::shared_ptr<ast::Hedge>> hedge_opt
%type <std::pair<std::shared_ptr<ast::GroupGraphPattern>, std::shared_ptr<ast::Term>>> truth_group truth_group_sub_with_tnorm
%type <std::shared_ptr<ast::Term>> fuzzy_tnorm
%type <std::vector<std::shared_ptr<ast::GroupGraphPattern>>> union_branch_list
%type <std::vector<std::shared_ptr<ast::TriplePattern>>> triples_same_subject_path property_list_path_not_empty
%type <std::shared_ptr<ast::PropertyPath>> verb_path_or_simple path path_alternative path_sequence path_elt_or_inverse path_elt path_primary
%type <ast::PathType> path_mod
%type <std::vector<std::shared_ptr<ast::Term>>> object_list

%type <std::shared_ptr<ast::Term>> var_or_term var_or_iri graph_term iri prefixed_name blank_node
%type <std::shared_ptr<ast::Term>> rdf_literal numeric_literal numeric_literal_unsigned numeric_literal_signed boolean_literal
%type <std::shared_ptr<ast::Variable>> var
%type <std::string> string

%type <std::shared_ptr<ast::Expression>> constraint expression conditional_or_expression conditional_and_expression relational_expression
%type <std::shared_ptr<ast::Expression>> additive_expression signed_multiplicative_expression multiplicative_expression unary_expression primary_expression
%type <std::shared_ptr<ast::Expression>> bracketted_expression builtin_call function_call iri_or_function aggregate
%type <std::vector<std::shared_ptr<ast::Expression>>> arg_list expression_list
%type <ast::ExpressionType> comparison_operator
%type <ast::AggregateType> aggregate_name
%type <bool> distinct_opt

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
    | prologue describe_query
    {
        $$ = std::move($2);
        $$->prologue = std::move($1);
        $$->loc = @$;
    }
    | prologue ask_query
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
    | prologue base_decl
    {
        $$ = std::move($1);
        $$->declarations.push_back(std::move($2));
        $$->loc = @$;
    }
    | prologue prefix_decl
    {
        $$ = std::move($1);
        $$->declarations.push_back(std::move($2));
        $$->loc = @$;
    }
    ;

// [5] BaseDecl ::= 'BASE' IRIREF
base_decl:
    BASE IRIREF
    {
        $$ = mkNode<ast::BaseDecl>(@$, std::move($2));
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
    select_clause dataset_clause_list where_clause solution_modifier
    {
        $$ = std::move($1);
        $$->datasetClauses = std::move($2);
        $$->where = std::move($3);
        $$->solutionModifier = std::move($4);
        $$->loc = @$;
    }
    ;

// [9] SelectClause ::= 'SELECT' ( 'DISTINCT' | 'REDUCED' )? ( ( Var | ( '(' Expression 'AS' Var ')' ) )+ | '*' )
select_clause:
    SELECT select_modifier_opt STAR
    {
        $$ = mkNode<ast::SelectQuery>(@$);
        $$->modifier = $2;
        $$->selectAll = true;
    }
    | SELECT select_modifier_opt projection_item_list
    {
        $$ = mkNode<ast::SelectQuery>(@$);
        $$->modifier = $2;
        $$->projection = std::move($3);
    }
    ;

select_modifier_opt:
    %empty
    {
        $$ = ast::SelectModifier::NONE;
    }
    | DISTINCT
    {
        $$ = ast::SelectModifier::DISTINCT;
    }
    | REDUCED
    {
        $$ = ast::SelectModifier::REDUCED;
    }
    ;

projection_item_list:
    projection_item
    {
        $$.push_back(std::move($1));
    }
    | projection_item_list projection_item
    {
        $$ = std::move($1);
        $$.push_back(std::move($2));
    }
    ;

projection_item:
    var
    {
        $$ = mkNode<ast::ProjectionItem>(@$, std::move($1), nullptr);
    }
    | LP expression AS var RP
    {
        $$ = mkNode<ast::ProjectionItem>(@$, std::move($4), std::move($2));
    }
    ;

// [11] DescribeQuery ::= 'DESCRIBE' ( VarOrIri+ | '*' ) DatasetClause* WhereClause? SolutionModifier
describe_query:
    describe_clause dataset_clause_list where_clause_opt solution_modifier
    {
        $$ = std::move($1);
        $$->datasetClauses = std::move($2);
        $$->where = std::move($3);
        $$->solutionModifier = std::move($4);
        $$->loc = @$;
    }
    ;

describe_clause:
    DESCRIBE STAR
    {
        $$ = mkNode<ast::DescribeQuery>(@$);
        $$->describeAll = true;
    }
    | DESCRIBE var_or_iri_list
    {
        $$ = mkNode<ast::DescribeQuery>(@$);
        $$->targets = std::move($2);
    }
    ;

var_or_iri_list:
    var_or_iri
    {
        $$.push_back(std::move($1));
    }
    | var_or_iri_list var_or_iri
    {
        $$ = std::move($1);
        $$.push_back(std::move($2));
    }
    ;

// [12] AskQuery ::= 'ASK' DatasetClause* WhereClause SolutionModifier
ask_query:
    ASK dataset_clause_list where_clause solution_modifier
    {
        $$ = mkNode<ast::AskQuery>(@$);
        $$->datasetClauses = std::move($2);
        $$->where = std::move($3);
        $$->solutionModifier = std::move($4);
    }
    ;

// [13] DatasetClause ::= 'FROM' ( DefaultGraphClause | NamedGraphClause )
dataset_clause_list:
    %empty
    {
    }
    | dataset_clause_list dataset_clause
    {
        $$ = std::move($1);
        $$.push_back(std::move($2));
    }
    ;

// [14] DefaultGraphClause ::= SourceSelector    [15] NamedGraphClause ::= 'NAMED' SourceSelector    [16] SourceSelector ::= iri
dataset_clause:
    FROM iri
    {
        $$ = mkNode<ast::DatasetClause>(@$, false, std::move($2));
    }
    | FROM NAMED iri
    {
        $$ = mkNode<ast::DatasetClause>(@$, true, std::move($3));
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

where_clause_opt:
    %empty
    {
        $$ = nullptr;
    }
    | where_clause
    {
        $$ = std::move($1);
    }
    ;

// [18] SolutionModifier ::= GroupClause? HavingClause? OrderClause? LimitOffsetClauses?
solution_modifier:
    group_clause_opt having_clause_opt order_clause_opt limit_offset_clauses_opt
    {
        $$ = mkNode<ast::SolutionModifier>(@$);
        $$->groupBy = std::move($1);
        $$->having = std::move($2);
        $$->orderBy = std::move($3);
        $$->limit = $4.first;
        $$->offset = $4.second;
    }
    ;

// [19] GroupClause ::= 'GROUP' 'BY' GroupCondition+
group_clause_opt:
    %empty
    {
    }
    | GROUP BY group_condition_list
    {
        $$ = std::move($3);
    }
    ;

group_condition_list:
    group_condition
    {
        $$.push_back(std::move($1));
    }
    | group_condition_list group_condition
    {
        $$ = std::move($1);
        $$.push_back(std::move($2));
    }
    ;

// [20] GroupCondition ::= BuiltInCall | FunctionCall | '(' Expression ( 'AS' Var )? ')' | Var
group_condition:
    builtin_call
    {
        $$ = mkNode<ast::GroupCondition>(@$, std::move($1), nullptr);
    }
    | function_call
    {
        $$ = mkNode<ast::GroupCondition>(@$, std::move($1), nullptr);
    }
    | LP expression RP
    {
        $$ = mkNode<ast::GroupCondition>(@$, std::move($2), nullptr);
    }
    | LP expression AS var RP
    {
        $$ = mkNode<ast::GroupCondition>(@$, std::move($2), std::move($4));
    }
    | var
    {
        $$ = mkNode<ast::GroupCondition>(@$, mkNode<ast::TermExpression>(@1, std::move($1)), nullptr);
    }
    ;

// [21] HavingClause ::= 'HAVING' HavingCondition+    [22] HavingCondition ::= Constraint
having_clause_opt:
    %empty
    {
    }
    | HAVING having_condition_list
    {
        $$ = std::move($2);
    }
    ;

having_condition_list:
    constraint
    {
        $$.push_back(std::move($1));
    }
    | having_condition_list constraint
    {
        $$ = std::move($1);
        $$.push_back(std::move($2));
    }
    ;

// [23] OrderClause ::= 'ORDER' 'BY' OrderCondition+
order_clause_opt:
    %empty
    {
    }
    | ORDER BY order_condition_list
    {
        $$ = std::move($3);
    }
    ;

order_condition_list:
    order_condition
    {
        $$.push_back(std::move($1));
    }
    | order_condition_list order_condition
    {
        $$ = std::move($1);
        $$.push_back(std::move($2));
    }
    ;

// [24] OrderCondition ::= ( ( 'ASC' | 'DESC' ) BrackettedExpression ) | ( Constraint | Var )
order_condition:
    ASC bracketted_expression
    {
        $$ = mkNode<ast::OrderCondition>(@$, ast::OrderType::ASCENDING, std::move($2));
    }
    | DESC bracketted_expression
    {
        $$ = mkNode<ast::OrderCondition>(@$, ast::OrderType::DESCENDING, std::move($2));
    }
    | constraint
    {
        $$ = mkNode<ast::OrderCondition>(@$, ast::OrderType::DEFAULT, std::move($1));
    }
    | var
    {
        $$ = mkNode<ast::OrderCondition>(@$, ast::OrderType::DEFAULT, mkNode<ast::TermExpression>(@1, std::move($1)));
    }
    ;

// [25] LimitOffsetClauses ::= LimitClause OffsetClause? | OffsetClause LimitClause?
limit_offset_clauses_opt:
    %empty
    {
    }
    | limit_clause
    {
        $$.first = $1;
    }
    | limit_clause offset_clause
    {
        $$.first = $1;
        $$.second = $2;
    }
    | offset_clause
    {
        $$.second = $1;
    }
    | offset_clause limit_clause
    {
        $$.first = $2;
        $$.second = $1;
    }
    ;

// [26] LimitClause ::= 'LIMIT' INTEGER
limit_clause:
    LIMIT INTEGER
    {
        try {
            $$ = std::stoull($2);
        } catch (const std::out_of_range&) {
            error(@2, "LIMIT value " + $2 + " is out of range");
        }
    }
    ;

// [27] OffsetClause ::= 'OFFSET' INTEGER
offset_clause:
    OFFSET INTEGER
    {
        try {
            $$ = std::stoull($2);
        } catch (const std::out_of_range&) {
            error(@2, "OFFSET value " + $2 + " is out of range");
        }
    }
    ;

// [53] GroupGraphPattern ::= '{' ( SubSelect | GroupGraphPatternSub ) '}'
group_graph_pattern:
    LBRACE group_graph_pattern_sub RBRACE
    {
        $$ = std::move($2);
        $$->loc = @$;
    }
    ;

// [54] GroupGraphPatternSub ::= TriplesBlock? ( GraphPatternNotTriples '.'? TriplesBlock? )*
group_graph_pattern_sub:
    triples_block_opt
    {
        $$ = mkNode<ast::GroupGraphPattern>(@$);
        if ($1) $$->elements.push_back(std::move($1));
    }
    | group_graph_pattern_sub graph_pattern_not_triples dot_opt triples_block_opt
    {
        $$ = std::move($1);
        $$->elements.push_back(std::move($2));
        if ($4) $$->elements.push_back(std::move($4));
    }
    ;

dot_opt:
    %empty
    | DOT
    ;

// [55] TriplesBlock ::= TriplesSameSubjectPath ( '.' TriplesBlock? )?
// Written left-recursively; the optional final '.' is handled in triples_block_opt.
triples_block_opt:
    %empty
    {
        $$ = nullptr;
    }
    | triples_block
    {
        $$ = std::move($1);
    }
    | triples_block DOT
    {
        $$ = std::move($1);
    }
    ;

triples_block:
    triples_same_subject_path
    {
        $$ = mkNode<ast::TriplesBlock>(@$);
        $$->triples = std::move($1);
    }
    | triples_block DOT triples_same_subject_path
    {
        $$ = std::move($1);
        for (auto& triple : $3) $$->triples.push_back(std::move(triple));
        $$->loc = @$;
    }
    ;

// [56] GraphPatternNotTriples ::= GroupOrUnionGraphPattern | OptionalGraphPattern | MinusGraphPattern | GraphGraphPattern
//                                | ServiceGraphPattern | Filter | Bind | InlineData
//                                | TruthGraphPattern (fuzzy extension, [T1])
graph_pattern_not_triples:
    group_or_union_graph_pattern
    {
        $$ = std::move($1);
    }
    | optional_graph_pattern
    {
        $$ = std::move($1);
    }
    | graph_graph_pattern
    {
        $$ = std::move($1);
    }
    | truth_graph_pattern
    {
        $$ = std::move($1);
    }
    | filter
    {
        $$ = std::move($1);
    }
    | bind
    {
        $$ = std::move($1);
    }
    ;

// [57] OptionalGraphPattern ::= 'OPTIONAL' GroupGraphPattern
optional_graph_pattern:
    OPTIONAL group_graph_pattern
    {
        $$ = mkNode<ast::OptionalGraphPattern>(@$, std::move($2));
    }
    ;

// [58] GraphGraphPattern ::= 'GRAPH' VarOrIri GroupGraphPattern
graph_graph_pattern:
    GRAPH var_or_iri group_graph_pattern
    {
        $$ = mkNode<ast::GraphGraphPattern>(@$, std::move($2), std::move($3));
    }
    ;

// Fuzzy extension (not part of SPARQL 1.1):
// [T1] TruthGraphPattern ::= 'TRUTH' TruthTarget? 'OF' Hedge? TruthGroup
truth_graph_pattern:
    TRUTH truth_target_opt OF hedge_opt truth_group
    {
        $$ = mkNode<ast::TruthGraphPattern>(@$, std::move($2), std::move($4), std::move($5.second), std::move($5.first));
    }
    ;

// [T2] TruthTarget ::= Var | NumericLiteralUnsigned
truth_target_opt:
    %empty
    {
        $$ = nullptr;
    }
    | var
    {
        $$ = std::move($1);
    }
    | numeric_literal_unsigned
    {
        $$ = std::move($1);
    }
    ;

// [T3] Hedge ::= 'VERY' | 'EXTREMELY' | 'MORE_OR_LESS' | 'NOT' | 'HEDGED' '(' iri ')'
hedge_opt:
    %empty
    {
        $$ = nullptr;
    }
    | VERY
    {
        $$ = mkNode<ast::Hedge>(@$, ast::HedgeType::VERY, nullptr);
    }
    | EXTREMELY
    {
        $$ = mkNode<ast::Hedge>(@$, ast::HedgeType::EXTREMELY, nullptr);
    }
    | MORE_OR_LESS
    {
        $$ = mkNode<ast::Hedge>(@$, ast::HedgeType::MORE_OR_LESS, nullptr);
    }
    | NOT
    {
        $$ = mkNode<ast::Hedge>(@$, ast::HedgeType::NOT, nullptr);
    }
    | HEDGED LP iri RP
    {
        $$ = mkNode<ast::Hedge>(@$, ast::HedgeType::CUSTOM, std::move($3));
    }
    ;

// [T4] TruthGroup ::= '{' GroupGraphPatternSub ( FuzzyTNorm '.'? TriplesBlock? ( GraphPatternNotTriples '.'? TriplesBlock? )* )? '}'
// FuzzyTNorm may appear anywhere directly inside the block, at most once.
truth_group:
    LBRACE group_graph_pattern_sub RBRACE
    {
        $$.first = std::move($2);
        $$.first->loc = @$;
    }
    | LBRACE truth_group_sub_with_tnorm RBRACE
    {
        $$ = std::move($2);
        $$.first->loc = @$;
    }
    ;

truth_group_sub_with_tnorm:
    group_graph_pattern_sub fuzzy_tnorm dot_opt triples_block_opt
    {
        $$.first = std::move($1);
        $$.second = std::move($2);
        if ($4) $$.first->elements.push_back(std::move($4));
    }
    | truth_group_sub_with_tnorm graph_pattern_not_triples dot_opt triples_block_opt
    {
        $$ = std::move($1);
        $$.first->elements.push_back(std::move($2));
        if ($4) $$.first->elements.push_back(std::move($4));
    }
    ;

// [T5] FuzzyTNorm ::= 'FUZZY_TNORM' iri
fuzzy_tnorm:
    FUZZY_TNORM iri
    {
        $$ = std::move($2);
    }
    ;

// [60] Bind ::= 'BIND' '(' Expression 'AS' Var ')'
bind:
    BIND LP expression AS var RP
    {
        $$ = mkNode<ast::BindPattern>(@$, std::move($3), std::move($5));
    }
    ;

// [67] GroupOrUnionGraphPattern ::= GroupGraphPattern ( 'UNION' GroupGraphPattern )*
group_or_union_graph_pattern:
    union_branch_list
    {
        if ($1.size() == 1) {
            $$ = std::move($1.front());
        } else {
            $$ = mkNode<ast::UnionGraphPattern>(@$, std::move($1));
        }
    }
    ;

union_branch_list:
    group_graph_pattern
    {
        $$.push_back(std::move($1));
    }
    | union_branch_list UNION group_graph_pattern
    {
        $$ = std::move($1);
        $$.push_back(std::move($3));
    }
    ;

// [68] Filter ::= 'FILTER' Constraint
filter:
    FILTER constraint
    {
        $$ = mkNode<ast::FilterPattern>(@$, std::move($2));
    }
    ;

// [69] Constraint ::= BrackettedExpression | BuiltInCall | FunctionCall
constraint:
    bracketted_expression
    {
        $$ = std::move($1);
    }
    | builtin_call
    {
        $$ = std::move($1);
    }
    | function_call
    {
        $$ = std::move($1);
    }
    ;

// [70] FunctionCall ::= iri ArgList
function_call:
    iri arg_list
    {
        $$ = mkNode<ast::FunctionExpression>(@$, std::string(), std::move($1), std::move($2));
    }
    ;

// [71] ArgList ::= NIL | '(' 'DISTINCT'? Expression ( ',' Expression )* ')'
// (DISTINCT is only meaningful for custom aggregates and not supported)
arg_list:
    LP RP
    {
    }
    | LP expression_list RP
    {
        $$ = std::move($2);
    }
    ;

expression_list:
    expression
    {
        $$.push_back(std::move($1));
    }
    | expression_list COMMA expression
    {
        $$ = std::move($1);
        $$.push_back(std::move($3));
    }
    ;

// [81] TriplesSameSubjectPath ::= VarOrTerm PropertyListPathNotEmpty | TriplesNodePath PropertyListPath
// (TriplesNodePath, i.e. collections and blank node property lists, is not supported)
triples_same_subject_path:
    var_or_term property_list_path_not_empty
    {
        $$ = std::move($2);
        for (auto& triple : $$) triple->subject = $1;
    }
    ;

// [83] PropertyListPathNotEmpty ::= ( VerbPath | VerbSimple ) ObjectListPath ( ';' ( ( VerbPath | VerbSimple ) ObjectList )? )*
property_list_path_not_empty:
    verb_path_or_simple object_list
    {
        for (auto& object : $2) $$.push_back(makeTriple(drv, @$, $1, std::move(object)));
    }
    | property_list_path_not_empty SEMICOLON
    {
        $$ = std::move($1);
    }
    | property_list_path_not_empty SEMICOLON verb_path_or_simple object_list
    {
        $$ = std::move($1);
        for (auto& object : $4) $$.push_back(makeTriple(drv, @3 + @4, $3, std::move(object)));
    }
    ;

// [84] VerbPath ::= Path    [85] VerbSimple ::= Var
verb_path_or_simple:
    path
    {
        $$ = std::move($1);
    }
    | var
    {
        $$ = mkNode<ast::PropertyPath>(@$, std::move($1));
    }
    ;

// [79] ObjectList ::= Object ( ',' Object )*    [80] Object ::= GraphNode    [104] GraphNode ::= VarOrTerm | TriplesNode
object_list:
    var_or_term
    {
        $$.push_back(std::move($1));
    }
    | object_list COMMA var_or_term
    {
        $$ = std::move($1);
        $$.push_back(std::move($3));
    }
    ;

// [88] Path ::= PathAlternative
path:
    path_alternative
    {
        $$ = std::move($1);
    }
    ;

// [89] PathAlternative ::= PathSequence ( '|' PathSequence )*
path_alternative:
    path_sequence
    {
        $$ = std::move($1);
    }
    | path_alternative PIPE path_sequence
    {
        $$ = appendPath(drv, @$, ast::PathType::ALTERNATIVE, std::move($1), std::move($3));
    }
    ;

// [90] PathSequence ::= PathEltOrInverse ( '/' PathEltOrInverse )*
path_sequence:
    path_elt_or_inverse
    {
        $$ = std::move($1);
    }
    | path_sequence SLASH path_elt_or_inverse
    {
        $$ = appendPath(drv, @$, ast::PathType::SEQUENCE, std::move($1), std::move($3));
    }
    ;

// [92] PathEltOrInverse ::= PathElt | '^' PathElt
path_elt_or_inverse:
    path_elt
    {
        $$ = std::move($1);
    }
    | CARET path_elt
    {
        $$ = mkNode<ast::PropertyPath>(@$, ast::PathType::INVERSE, std::vector<std::shared_ptr<ast::PropertyPath>>{std::move($2)});
    }
    ;

// [91] PathElt ::= PathPrimary PathMod?
path_elt:
    path_primary
    {
        $$ = std::move($1);
    }
    | path_primary path_mod
    {
        $$ = mkNode<ast::PropertyPath>(@$, $2, std::vector<std::shared_ptr<ast::PropertyPath>>{std::move($1)});
    }
    ;

// [93] PathMod ::= '?' | '*' | '+'
path_mod:
    QUESTION
    {
        $$ = ast::PathType::ZERO_OR_ONE;
    }
    | STAR
    {
        $$ = ast::PathType::ZERO_OR_MORE;
    }
    | PLUS
    {
        $$ = ast::PathType::ONE_OR_MORE;
    }
    ;

// [94] PathPrimary ::= iri | 'a' | '!' PathNegatedPropertySet | '(' Path ')'
path_primary:
    iri
    {
        $$ = mkNode<ast::PropertyPath>(@$, std::move($1));
    }
    | A
    {
        $$ = mkNode<ast::PropertyPath>(@$, mkNode<ast::Iri>(@$, std::string(ast::kRdfTypeIri)));
    }
    | LP path RP
    {
        $$ = std::move($2);
    }
    ;

// [106] VarOrTerm ::= Var | GraphTerm
var_or_term:
    var
    {
        $$ = std::move($1);
    }
    | graph_term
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

// [109] GraphTerm ::= iri | RDFLiteral | NumericLiteral | BooleanLiteral | BlankNode | NIL
graph_term:
    iri
    {
        $$ = std::move($1);
    }
    | rdf_literal
    {
        $$ = std::move($1);
    }
    | numeric_literal
    {
        $$ = std::move($1);
    }
    | boolean_literal
    {
        $$ = std::move($1);
    }
    | blank_node
    {
        $$ = std::move($1);
    }
    ;

// [110] Expression ::= ConditionalOrExpression
expression:
    conditional_or_expression
    {
        $$ = std::move($1);
    }
    ;

// [111] ConditionalOrExpression ::= ConditionalAndExpression ( '||' ConditionalAndExpression )*
conditional_or_expression:
    conditional_and_expression
    {
        $$ = std::move($1);
    }
    | conditional_or_expression OR_OR conditional_and_expression
    {
        $$ = appendConjunction(drv, @$, ast::ExpressionType::CONJUNCTION_OR, std::move($1), std::move($3));
    }
    ;

// [112] ConditionalAndExpression ::= ValueLogical ( '&&' ValueLogical )*    [113] ValueLogical ::= RelationalExpression
conditional_and_expression:
    relational_expression
    {
        $$ = std::move($1);
    }
    | conditional_and_expression AND_AND relational_expression
    {
        $$ = appendConjunction(drv, @$, ast::ExpressionType::CONJUNCTION_AND, std::move($1), std::move($3));
    }
    ;

// [114] RelationalExpression ::= NumericExpression ( '=' NumericExpression | '!=' NumericExpression | ... )?
// [115] NumericExpression ::= AdditiveExpression    (IN and NOT IN are not supported)
relational_expression:
    additive_expression
    {
        $$ = std::move($1);
    }
    | additive_expression comparison_operator additive_expression
    {
        $$ = mkNode<ast::ComparisonExpression>(@$, $2, std::move($1), std::move($3));
    }
    ;

comparison_operator:
    EQUAL
    {
        $$ = ast::ExpressionType::COMPARE_EQUAL;
    }
    | NOT_EQUAL
    {
        $$ = ast::ExpressionType::COMPARE_NOTEQUAL;
    }
    | LESS
    {
        $$ = ast::ExpressionType::COMPARE_LESSTHAN;
    }
    | GREATER
    {
        $$ = ast::ExpressionType::COMPARE_GREATERTHAN;
    }
    | LESS_EQUAL
    {
        $$ = ast::ExpressionType::COMPARE_LESSTHANOREQUALTO;
    }
    | GREATER_EQUAL
    {
        $$ = ast::ExpressionType::COMPARE_GREATERTHANOREQUALTO;
    }
    ;

// [116] AdditiveExpression ::= MultiplicativeExpression ( '+' MultiplicativeExpression | '-' MultiplicativeExpression
//                              | ( NumericLiteralPositive | NumericLiteralNegative ) ( ( '*' UnaryExpression ) | ( '/' UnaryExpression ) )* )*
// A signed literal directly after an operand is an addition: `?a -1` is `?a + (-1)`, `?a -1 * ?b` is `?a + ((-1) * ?b)`.
additive_expression:
    multiplicative_expression
    {
        $$ = std::move($1);
    }
    | additive_expression PLUS multiplicative_expression
    {
        $$ = makeBinaryOperator(drv, @$, ast::ExpressionType::OPERATOR_PLUS, std::move($1), std::move($3));
    }
    | additive_expression MINUS multiplicative_expression
    {
        $$ = makeBinaryOperator(drv, @$, ast::ExpressionType::OPERATOR_MINUS, std::move($1), std::move($3));
    }
    | additive_expression signed_multiplicative_expression
    {
        $$ = makeBinaryOperator(drv, @$, ast::ExpressionType::OPERATOR_PLUS, std::move($1), std::move($2));
    }
    ;

signed_multiplicative_expression:
    numeric_literal_signed
    {
        $$ = mkNode<ast::TermExpression>(@$, std::move($1));
    }
    | signed_multiplicative_expression STAR unary_expression
    {
        $$ = makeBinaryOperator(drv, @$, ast::ExpressionType::OPERATOR_TIMES, std::move($1), std::move($3));
    }
    | signed_multiplicative_expression SLASH unary_expression
    {
        $$ = makeBinaryOperator(drv, @$, ast::ExpressionType::OPERATOR_DIVIDE, std::move($1), std::move($3));
    }
    ;

// [117] MultiplicativeExpression ::= UnaryExpression ( '*' UnaryExpression | '/' UnaryExpression )*
multiplicative_expression:
    unary_expression
    {
        $$ = std::move($1);
    }
    | multiplicative_expression STAR unary_expression
    {
        $$ = makeBinaryOperator(drv, @$, ast::ExpressionType::OPERATOR_TIMES, std::move($1), std::move($3));
    }
    | multiplicative_expression SLASH unary_expression
    {
        $$ = makeBinaryOperator(drv, @$, ast::ExpressionType::OPERATOR_DIVIDE, std::move($1), std::move($3));
    }
    ;

// [118] UnaryExpression ::= '!' PrimaryExpression | '+' PrimaryExpression | '-' PrimaryExpression | PrimaryExpression
unary_expression:
    BANG primary_expression
    {
        $$ = mkNode<ast::OperatorExpression>(@$, ast::ExpressionType::OPERATOR_NOT, std::vector<std::shared_ptr<ast::Expression>>{std::move($2)});
    }
    | PLUS primary_expression
    {
        $$ = mkNode<ast::OperatorExpression>(@$, ast::ExpressionType::OPERATOR_UNARY_PLUS, std::vector<std::shared_ptr<ast::Expression>>{std::move($2)});
    }
    | MINUS primary_expression
    {
        $$ = mkNode<ast::OperatorExpression>(@$, ast::ExpressionType::OPERATOR_UNARY_MINUS, std::vector<std::shared_ptr<ast::Expression>>{std::move($2)});
    }
    | primary_expression
    {
        $$ = std::move($1);
    }
    ;

// [119] PrimaryExpression ::= BrackettedExpression | BuiltInCall | iriOrFunction | RDFLiteral | NumericLiteral | BooleanLiteral | Var
primary_expression:
    bracketted_expression
    {
        $$ = std::move($1);
    }
    | builtin_call
    {
        $$ = std::move($1);
    }
    | iri_or_function
    {
        $$ = std::move($1);
    }
    | rdf_literal
    {
        $$ = mkNode<ast::TermExpression>(@$, std::move($1));
    }
    | numeric_literal
    {
        $$ = mkNode<ast::TermExpression>(@$, std::move($1));
    }
    | boolean_literal
    {
        $$ = mkNode<ast::TermExpression>(@$, std::move($1));
    }
    | var
    {
        $$ = mkNode<ast::TermExpression>(@$, std::move($1));
    }
    ;

// [120] BrackettedExpression ::= '(' Expression ')'
bracketted_expression:
    LP expression RP
    {
        $$ = std::move($2);
    }
    ;

// [121] BuiltInCall ::= Aggregate | 'STR' '(' Expression ')' | 'LANG' '(' Expression ')' | ...
// All builtin functions share one token and are parsed with an ArgList; their arity is checked later.
// (EXISTS and NOT EXISTS are not supported)
builtin_call:
    aggregate
    {
        $$ = std::move($1);
    }
    | BUILTIN arg_list
    {
        $$ = mkNode<ast::FunctionExpression>(@$, std::move($1), nullptr, std::move($2));
    }
    ;

// [127] Aggregate ::= 'COUNT' '(' 'DISTINCT'? ( '*' | Expression ) ')' | 'SUM' '(' 'DISTINCT'? Expression ')' | ...
//                   | 'GROUP_CONCAT' '(' 'DISTINCT'? Expression ( ';' 'SEPARATOR' '=' String )? ')'
aggregate:
    COUNT LP distinct_opt STAR RP
    {
        $$ = mkNode<ast::AggregateExpression>(@$, ast::AggregateType::COUNT, $3, nullptr);
    }
    | COUNT LP distinct_opt expression RP
    {
        $$ = mkNode<ast::AggregateExpression>(@$, ast::AggregateType::COUNT, $3, std::move($4));
    }
    | aggregate_name LP distinct_opt expression RP
    {
        $$ = mkNode<ast::AggregateExpression>(@$, $1, $3, std::move($4));
    }
    | GROUP_CONCAT LP distinct_opt expression RP
    {
        $$ = mkNode<ast::AggregateExpression>(@$, ast::AggregateType::GROUP_CONCAT, $3, std::move($4));
    }
    | GROUP_CONCAT LP distinct_opt expression SEMICOLON SEPARATOR EQUAL string RP
    {
        auto aggregate = mkNode<ast::AggregateExpression>(@$, ast::AggregateType::GROUP_CONCAT, $3, std::move($4));
        aggregate->separator = std::move($8);
        $$ = std::move(aggregate);
    }
    ;

aggregate_name:
    SUM
    {
        $$ = ast::AggregateType::SUM;
    }
    | MIN
    {
        $$ = ast::AggregateType::MIN;
    }
    | MAX
    {
        $$ = ast::AggregateType::MAX;
    }
    | AVG
    {
        $$ = ast::AggregateType::AVG;
    }
    | SAMPLE
    {
        $$ = ast::AggregateType::SAMPLE;
    }
    ;

distinct_opt:
    %empty
    {
        $$ = false;
    }
    | DISTINCT
    {
        $$ = true;
    }
    ;

// [128] iriOrFunction ::= iri ArgList?
iri_or_function:
    iri
    {
        $$ = mkNode<ast::TermExpression>(@$, std::move($1));
    }
    | iri arg_list
    {
        $$ = mkNode<ast::FunctionExpression>(@$, std::string(), std::move($1), std::move($2));
    }
    ;

// [129] RDFLiteral ::= String ( LANGTAG | ( '^^' iri ) )?
rdf_literal:
    string
    {
        $$ = mkNode<ast::Literal>(@$, ast::LiteralType::STRING, std::move($1));
    }
    | string LANGTAG
    {
        auto literal = mkNode<ast::Literal>(@$, ast::LiteralType::LANG_STRING, std::move($1));
        literal->langTag = std::move($2);
        $$ = std::move(literal);
    }
    | string DOUBLE_CARET iri
    {
        auto literal = mkNode<ast::Literal>(@$, ast::LiteralType::TYPED, std::move($1));
        literal->datatype = std::move($3);
        $$ = std::move(literal);
    }
    ;

// [130] NumericLiteral ::= NumericLiteralUnsigned | NumericLiteralPositive | NumericLiteralNegative
numeric_literal:
    numeric_literal_unsigned
    {
        $$ = std::move($1);
    }
    | numeric_literal_signed
    {
        $$ = std::move($1);
    }
    ;

// [131] NumericLiteralUnsigned ::= INTEGER | DECIMAL | DOUBLE
numeric_literal_unsigned:
    INTEGER
    {
        $$ = mkNode<ast::Literal>(@$, ast::LiteralType::INTEGER, std::move($1));
    }
    | DECIMAL
    {
        $$ = mkNode<ast::Literal>(@$, ast::LiteralType::DECIMAL, std::move($1));
    }
    | DOUBLE
    {
        $$ = mkNode<ast::Literal>(@$, ast::LiteralType::DOUBLE, std::move($1));
    }
    ;

// [132] NumericLiteralPositive ::= INTEGER_POSITIVE | ...    [133] NumericLiteralNegative ::= INTEGER_NEGATIVE | ...
numeric_literal_signed:
    INTEGER_POSITIVE
    {
        $$ = mkNode<ast::Literal>(@$, ast::LiteralType::INTEGER, std::move($1));
    }
    | DECIMAL_POSITIVE
    {
        $$ = mkNode<ast::Literal>(@$, ast::LiteralType::DECIMAL, std::move($1));
    }
    | DOUBLE_POSITIVE
    {
        $$ = mkNode<ast::Literal>(@$, ast::LiteralType::DOUBLE, std::move($1));
    }
    | INTEGER_NEGATIVE
    {
        $$ = mkNode<ast::Literal>(@$, ast::LiteralType::INTEGER, std::move($1));
    }
    | DECIMAL_NEGATIVE
    {
        $$ = mkNode<ast::Literal>(@$, ast::LiteralType::DECIMAL, std::move($1));
    }
    | DOUBLE_NEGATIVE
    {
        $$ = mkNode<ast::Literal>(@$, ast::LiteralType::DOUBLE, std::move($1));
    }
    ;

// [134] BooleanLiteral ::= 'true' | 'false'
boolean_literal:
    TRUE
    {
        $$ = mkNode<ast::Literal>(@$, ast::LiteralType::BOOLEAN, std::string("true"));
    }
    | FALSE
    {
        $$ = mkNode<ast::Literal>(@$, ast::LiteralType::BOOLEAN, std::string("false"));
    }
    ;

// [135] String ::= STRING_LITERAL1 | STRING_LITERAL2 | STRING_LITERAL_LONG1 | STRING_LITERAL_LONG2
string:
    STRING_LITERAL
    {
        $$ = std::move($1);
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

// [138] BlankNode ::= BLANK_NODE_LABEL | ANON
blank_node:
    BLANK_NODE_LABEL
    {
        $$ = mkNode<ast::BlankNode>(@$, std::move($1), false);
    }
    | ANON
    {
        $$ = mkNode<ast::BlankNode>(@$, std::string(), true);
    }
    ;
%%

void
gengodb::sparql::parser::error (const location_type& l, const std::string& m)
{
  drv.scanEnd();
  throw gengodb::sparql::SparqlSyntaxError(m, l);
}
