#ifndef GENGODB_COMPILER_FRONTEND_SPARQL_AST_QUERY_NODE_H
#define GENGODB_COMPILER_FRONTEND_SPARQL_AST_QUERY_NODE_H

#include "gengodb/compiler/frontend/sparql/ast/ast_node.h"
#include "gengodb/compiler/frontend/sparql/ast/graph_pattern.h"
#include "gengodb/compiler/frontend/sparql/ast/term.h"

#include <memory>
#include <string>
#include <vector>

namespace gengodb::sparql::ast {

class PrefixDecl : public AstNode {
   public:
   PrefixDecl(std::string prefix, std::string iri) : AstNode(NodeType::PREFIX_DECL), prefix(std::move(prefix)), iri(std::move(iri)) {}

   std::string prefix;
   std::string iri;
};

class Prologue : public AstNode {
   public:
   Prologue() : AstNode(NodeType::PROLOGUE) {}

   std::vector<std::shared_ptr<PrefixDecl>> prefixDecls;
};

enum class QueryType : uint8_t {
   SELECT,
};

class QueryNode : public AstNode {
   public:
   explicit QueryNode(QueryType queryType) : AstNode(NodeType::QUERY), queryType(queryType) {}

   QueryType queryType;
   std::shared_ptr<Prologue> prologue;
};

class SelectQuery : public QueryNode {
   public:
   static constexpr QueryType cType = QueryType::SELECT;
   SelectQuery() : QueryNode(cType) {}

   bool selectAll = false;
   std::vector<std::shared_ptr<Variable>> projection;
   std::shared_ptr<GroupGraphPattern> where;
};

} // namespace gengodb::sparql::ast

#endif // GENGODB_COMPILER_FRONTEND_SPARQL_AST_QUERY_NODE_H
