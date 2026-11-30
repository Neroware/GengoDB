#ifndef GENGODB_COMPILER_FRONTEND_SPARQL_AST_AST_NODE_H
#define GENGODB_COMPILER_FRONTEND_SPARQL_AST_AST_NODE_H

#include "gengodb/compiler/frontend/sparql/generated/sparql_location.hh"
#include <cstdint>

namespace gengodb::sparql::ast {

enum class NodeType : uint8_t {
   QUERY,
   PROLOGUE,
   PREFIX_DECL,
   GROUP_GRAPH_PATTERN,
   TRIPLES_BLOCK,
   TRIPLE_PATTERN,
   TERM,
};

class AstNode {
   public:
   explicit AstNode(NodeType type) : nodeType(type) {}
   virtual ~AstNode() = default;

   NodeType nodeType;
   location loc;
};

} // namespace gengodb::sparql::ast

#endif // GENGODB_COMPILER_FRONTEND_SPARQL_AST_AST_NODE_H
