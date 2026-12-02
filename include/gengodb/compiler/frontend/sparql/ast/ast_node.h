#ifndef GENGODB_COMPILER_FRONTEND_SPARQL_AST_AST_NODE_H
#define GENGODB_COMPILER_FRONTEND_SPARQL_AST_AST_NODE_H

#include "gengodb/compiler/frontend/sparql/generated/location.hh"
#include <cstdint>

namespace gengodb::sparql::ast {

enum class NodeType : uint8_t {
   QUERY,
   PROLOGUE,
   BASE_DECL,
   PREFIX_DECL,
   DATASET_CLAUSE,
   PROJECTION_ITEM,
   SOLUTION_MODIFIER,
   GROUP_CONDITION,
   ORDER_CONDITION,
   GRAPH_PATTERN,
   HEDGE,
   TRIPLE_PATTERN,
   PROPERTY_PATH,
   TERM,
   EXPRESSION,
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
