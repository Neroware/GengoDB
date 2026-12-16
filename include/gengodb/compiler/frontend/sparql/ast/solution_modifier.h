#ifndef GENGODB_COMPILER_FRONTEND_SPARQL_AST_SOLUTION_MODIFIER_H
#define GENGODB_COMPILER_FRONTEND_SPARQL_AST_SOLUTION_MODIFIER_H

#include "gengodb/compiler/frontend/sparql/ast/ast_node.h"
#include "gengodb/compiler/frontend/sparql/ast/expression.h"
#include "gengodb/compiler/frontend/sparql/ast/term.h"

#include <memory>
#include <optional>
#include <vector>

namespace gengodb::sparql::ast {

class GroupCondition : public AstNode {
   public:
   GroupCondition(std::shared_ptr<Expression> expression, std::shared_ptr<Variable> alias) : AstNode(NodeType::GROUP_CONDITION), expression(std::move(expression)), alias(std::move(alias)) {}

   std::shared_ptr<Expression> expression;
   std::shared_ptr<Variable> alias;
};

enum class OrderType : uint8_t {
   DEFAULT,
   ASCENDING,
   DESCENDING,
};

class OrderCondition : public AstNode {
   public:
   OrderCondition(OrderType orderType, std::shared_ptr<Expression> expression) : AstNode(NodeType::ORDER_CONDITION), orderType(orderType), expression(std::move(expression)) {}

   OrderType orderType;
   std::shared_ptr<Expression> expression;
};

class SolutionModifier : public AstNode {
   public:
   SolutionModifier() : AstNode(NodeType::SOLUTION_MODIFIER) {}

   std::vector<std::shared_ptr<GroupCondition>> groupBy;
   std::vector<std::shared_ptr<Expression>> having;
   std::vector<std::shared_ptr<OrderCondition>> orderBy;
   std::optional<uint64_t> limit;
   std::optional<uint64_t> offset;
};

} // namespace gengodb::sparql::ast

#endif // GENGODB_COMPILER_FRONTEND_SPARQL_AST_SOLUTION_MODIFIER_H
