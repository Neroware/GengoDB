#ifndef GENGODB_COMPILER_FRONTEND_SPARQL_AST_GRAPH_PATTERN_H
#define GENGODB_COMPILER_FRONTEND_SPARQL_AST_GRAPH_PATTERN_H

#include "gengodb/compiler/frontend/sparql/ast/ast_node.h"
#include "gengodb/compiler/frontend/sparql/ast/expression.h"
#include "gengodb/compiler/frontend/sparql/ast/property_path.h"
#include "gengodb/compiler/frontend/sparql/ast/term.h"

#include <memory>
#include <vector>

namespace gengodb::sparql::ast {

class TriplePattern : public AstNode {
   public:
   TriplePattern(std::shared_ptr<Term> subject, std::shared_ptr<Term> predicate, std::shared_ptr<PropertyPath> path, std::shared_ptr<Term> object)
      : AstNode(NodeType::TRIPLE_PATTERN), subject(std::move(subject)), predicate(std::move(predicate)), path(std::move(path)), object(std::move(object)) {}

   std::shared_ptr<Term> subject;
   std::shared_ptr<Term> predicate;
   std::shared_ptr<PropertyPath> path;
   std::shared_ptr<Term> object;
};

enum class GraphPatternType : uint8_t {
   GROUP,
   TRIPLES_BLOCK,
   OPTIONAL,
   MINUS,
   UNION,
   GRAPH,
   TRUTH,
   FILTER,
   BIND,
};

class GraphPattern : public AstNode {
   public:
   explicit GraphPattern(GraphPatternType patternType) : AstNode(NodeType::GRAPH_PATTERN), patternType(patternType) {}

   GraphPatternType patternType;
};

class GroupGraphPattern : public GraphPattern {
   public:
   static constexpr GraphPatternType cType = GraphPatternType::GROUP;
   GroupGraphPattern() : GraphPattern(cType) {}

   std::vector<std::shared_ptr<GraphPattern>> elements;
};

class TriplesBlock : public GraphPattern {
   public:
   static constexpr GraphPatternType cType = GraphPatternType::TRIPLES_BLOCK;
   TriplesBlock() : GraphPattern(cType) {}

   std::vector<std::shared_ptr<TriplePattern>> triples;
};

class OptionalGraphPattern : public GraphPattern {
   public:
   static constexpr GraphPatternType cType = GraphPatternType::OPTIONAL;
   explicit OptionalGraphPattern(std::shared_ptr<GroupGraphPattern> pattern) : GraphPattern(cType), pattern(std::move(pattern)) {}

   std::shared_ptr<GroupGraphPattern> pattern;
};

class MinusGraphPattern : public GraphPattern {
   public:
   static constexpr GraphPatternType cType = GraphPatternType::MINUS;
   explicit MinusGraphPattern(std::shared_ptr<GroupGraphPattern> pattern) : GraphPattern(cType), pattern(std::move(pattern)) {}

   std::shared_ptr<GroupGraphPattern> pattern;
};

class UnionGraphPattern : public GraphPattern {
   public:
   static constexpr GraphPatternType cType = GraphPatternType::UNION;
   explicit UnionGraphPattern(std::vector<std::shared_ptr<GroupGraphPattern>> branches) : GraphPattern(cType), branches(std::move(branches)) {}

   std::vector<std::shared_ptr<GroupGraphPattern>> branches;
};

class GraphGraphPattern : public GraphPattern {
   public:
   static constexpr GraphPatternType cType = GraphPatternType::GRAPH;
   GraphGraphPattern(std::shared_ptr<Term> graph, std::shared_ptr<GroupGraphPattern> pattern) : GraphPattern(cType), graph(std::move(graph)), pattern(std::move(pattern)) {}

   std::shared_ptr<Term> graph;
   std::shared_ptr<GroupGraphPattern> pattern;
};

enum class HedgeType : uint8_t {
   VERY,
   EXTREMELY,
   MORE_OR_LESS,
   NOT,
   CUSTOM,
};

class Hedge : public AstNode {
   public:
   Hedge(HedgeType hedgeType, std::shared_ptr<Term> iri) : AstNode(NodeType::HEDGE), hedgeType(hedgeType), iri(std::move(iri)) {}

   HedgeType hedgeType;
   std::shared_ptr<Term> iri;
};

class TruthGraphPattern : public GraphPattern {
   public:
   static constexpr GraphPatternType cType = GraphPatternType::TRUTH;
   TruthGraphPattern(std::shared_ptr<Term> target, std::shared_ptr<Hedge> hedge, std::shared_ptr<Term> norm, std::shared_ptr<GroupGraphPattern> pattern) : GraphPattern(cType), target(std::move(target)), hedge(std::move(hedge)), norm(std::move(norm)), pattern(std::move(pattern)) {}

   std::shared_ptr<Term> target;
   std::shared_ptr<Hedge> hedge;
   std::shared_ptr<Term> norm;
   std::shared_ptr<GroupGraphPattern> pattern;
};

class FilterPattern : public GraphPattern {
   public:
   static constexpr GraphPatternType cType = GraphPatternType::FILTER;
   explicit FilterPattern(std::shared_ptr<Expression> constraint) : GraphPattern(cType), constraint(std::move(constraint)) {}

   std::shared_ptr<Expression> constraint;
};

class BindPattern : public GraphPattern {
   public:
   static constexpr GraphPatternType cType = GraphPatternType::BIND;
   BindPattern(std::shared_ptr<Expression> expression, std::shared_ptr<Variable> variable) : GraphPattern(cType), expression(std::move(expression)), variable(std::move(variable)) {}

   std::shared_ptr<Expression> expression;
   std::shared_ptr<Variable> variable;
};

} // namespace gengodb::sparql::ast

#endif // GENGODB_COMPILER_FRONTEND_SPARQL_AST_GRAPH_PATTERN_H
