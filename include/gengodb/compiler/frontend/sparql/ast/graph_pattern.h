#ifndef GENGODB_COMPILER_FRONTEND_SPARQL_AST_GRAPH_PATTERN_H
#define GENGODB_COMPILER_FRONTEND_SPARQL_AST_GRAPH_PATTERN_H

#include "gengodb/compiler/frontend/sparql/ast/ast_node.h"
#include "gengodb/compiler/frontend/sparql/ast/term.h"

#include <memory>
#include <vector>

namespace gengodb::sparql::ast {

class TriplePattern : public AstNode {
   public:
   TriplePattern(std::shared_ptr<Term> subject, std::shared_ptr<Term> predicate, std::shared_ptr<Term> object)
      : AstNode(NodeType::TRIPLE_PATTERN), subject(std::move(subject)), predicate(std::move(predicate)), object(std::move(object)) {}

   std::shared_ptr<Term> subject;
   std::shared_ptr<Term> predicate;
   std::shared_ptr<Term> object;
};

class TriplesBlock : public AstNode {
   public:
   TriplesBlock() : AstNode(NodeType::TRIPLES_BLOCK) {}

   std::vector<std::shared_ptr<TriplePattern>> triples;
};

class GroupGraphPattern : public AstNode {
   public:
   GroupGraphPattern() : AstNode(NodeType::GROUP_GRAPH_PATTERN) {}

   std::vector<std::shared_ptr<AstNode>> elements;
};

} // namespace gengodb::sparql::ast

#endif // GENGODB_COMPILER_FRONTEND_SPARQL_AST_GRAPH_PATTERN_H
