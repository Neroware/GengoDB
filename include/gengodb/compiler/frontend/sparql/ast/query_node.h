#ifndef GENGODB_COMPILER_FRONTEND_SPARQL_AST_QUERY_NODE_H
#define GENGODB_COMPILER_FRONTEND_SPARQL_AST_QUERY_NODE_H

#include "gengodb/compiler/frontend/sparql/ast/ast_node.h"
#include "gengodb/compiler/frontend/sparql/ast/expression.h"
#include "gengodb/compiler/frontend/sparql/ast/graph_pattern.h"
#include "gengodb/compiler/frontend/sparql/ast/solution_modifier.h"
#include "gengodb/compiler/frontend/sparql/ast/term.h"

#include <memory>
#include <string>
#include <vector>

namespace gengodb::sparql::ast {

class BaseDecl : public AstNode {
   public:
   explicit BaseDecl(std::string iri) : AstNode(NodeType::BASE_DECL), iri(std::move(iri)) {}

   std::string iri;
};

class PrefixDecl : public AstNode {
   public:
   PrefixDecl(std::string prefix, std::string iri) : AstNode(NodeType::PREFIX_DECL), prefix(std::move(prefix)), iri(std::move(iri)) {}

   std::string prefix;
   std::string iri;
};

class Prologue : public AstNode {
   public:
   Prologue() : AstNode(NodeType::PROLOGUE) {}

   std::vector<std::shared_ptr<AstNode>> declarations;
};

class DatasetClause : public AstNode {
   public:
   DatasetClause(bool named, std::shared_ptr<Term> iri) : AstNode(NodeType::DATASET_CLAUSE), named(named), iri(std::move(iri)) {}

   bool named;
   std::shared_ptr<Term> iri;
};

class ProjectionItem : public AstNode {
   public:
   ProjectionItem(std::shared_ptr<Variable> variable, std::shared_ptr<Expression> expression) : AstNode(NodeType::PROJECTION_ITEM), variable(std::move(variable)), expression(std::move(expression)) {}

   std::shared_ptr<Variable> variable;
   std::shared_ptr<Expression> expression;
};

enum class QueryType : uint8_t {
   SELECT,
   DESCRIBE,
   ASK,
};

class QueryNode : public AstNode {
   public:
   explicit QueryNode(QueryType queryType) : AstNode(NodeType::QUERY), queryType(queryType) {}

   QueryType queryType;
   std::shared_ptr<Prologue> prologue;
   std::vector<std::shared_ptr<DatasetClause>> datasetClauses;
   std::shared_ptr<GroupGraphPattern> where;
   std::shared_ptr<SolutionModifier> solutionModifier;
};

enum class SelectModifier : uint8_t {
   NONE,
   DISTINCT,
   REDUCED,
};

class SelectQuery : public QueryNode {
   public:
   static constexpr QueryType cType = QueryType::SELECT;
   SelectQuery() : QueryNode(cType) {}

   SelectModifier modifier = SelectModifier::NONE;
   bool selectAll = false;
   std::vector<std::shared_ptr<ProjectionItem>> projection;
};

class DescribeQuery : public QueryNode {
   public:
   static constexpr QueryType cType = QueryType::DESCRIBE;
   DescribeQuery() : QueryNode(cType) {}

   bool describeAll = false;
   std::vector<std::shared_ptr<Term>> targets;
};

class AskQuery : public QueryNode {
   public:
   static constexpr QueryType cType = QueryType::ASK;
   AskQuery() : QueryNode(cType) {}
};

} // namespace gengodb::sparql::ast

#endif // GENGODB_COMPILER_FRONTEND_SPARQL_AST_QUERY_NODE_H
