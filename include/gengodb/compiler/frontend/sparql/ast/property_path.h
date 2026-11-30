#ifndef GENGODB_COMPILER_FRONTEND_SPARQL_AST_PROPERTY_PATH_H
#define GENGODB_COMPILER_FRONTEND_SPARQL_AST_PROPERTY_PATH_H

#include "gengodb/compiler/frontend/sparql/ast/ast_node.h"
#include "gengodb/compiler/frontend/sparql/ast/term.h"

#include <memory>
#include <vector>

namespace gengodb::sparql::ast {

enum class PathType : uint8_t {
   PREDICATE,
   INVERSE,
   SEQUENCE,
   ALTERNATIVE,
   ZERO_OR_ONE,
   ZERO_OR_MORE,
   ONE_OR_MORE,
};

// [88]-[95] Negated property sets (`!p`) are not supported.
class PropertyPath : public AstNode {
   public:
   explicit PropertyPath(std::shared_ptr<Term> predicate) : AstNode(NodeType::PROPERTY_PATH), pathType(PathType::PREDICATE), predicate(std::move(predicate)) {}
   PropertyPath(PathType pathType, std::vector<std::shared_ptr<PropertyPath>> children) : AstNode(NodeType::PROPERTY_PATH), pathType(pathType), children(std::move(children)) {}

   PathType pathType;
   std::shared_ptr<Term> predicate;
   std::vector<std::shared_ptr<PropertyPath>> children;
};

} // namespace gengodb::sparql::ast

#endif // GENGODB_COMPILER_FRONTEND_SPARQL_AST_PROPERTY_PATH_H
