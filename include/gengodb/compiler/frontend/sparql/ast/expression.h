#ifndef GENGODB_COMPILER_FRONTEND_SPARQL_AST_EXPRESSION_H
#define GENGODB_COMPILER_FRONTEND_SPARQL_AST_EXPRESSION_H

#include "gengodb/compiler/frontend/sparql/ast/ast_node.h"
#include "gengodb/compiler/frontend/sparql/ast/term.h"

#include <memory>
#include <optional>
#include <string>
#include <vector>

// Expressions of SPARQL 1.1 §17 / grammar rules [110]-[128]

namespace gengodb::sparql::ast {

enum class ExpressionClass : uint8_t {
   TERM,
   CONJUNCTION,
   COMPARISON,
   OPERATOR,
   FUNCTION,
   AGGREGATE,
};

enum class ExpressionType : uint8_t {
   VALUE,

   CONJUNCTION_OR,
   CONJUNCTION_AND,

   COMPARE_EQUAL,
   COMPARE_NOTEQUAL,
   COMPARE_LESSTHAN,
   COMPARE_GREATERTHAN,
   COMPARE_LESSTHANOREQUALTO,
   COMPARE_GREATERTHANOREQUALTO,

   OPERATOR_PLUS,
   OPERATOR_MINUS,
   OPERATOR_TIMES,
   OPERATOR_DIVIDE,
   OPERATOR_NOT,
   OPERATOR_UNARY_PLUS,
   OPERATOR_UNARY_MINUS,

   FUNCTION,
   AGGREGATE,
};

class Expression : public AstNode {
   public:
   Expression(ExpressionClass exprClass, ExpressionType type) : AstNode(NodeType::EXPRESSION), exprClass(exprClass), type(type) {}

   ExpressionClass exprClass;
   ExpressionType type;
};

class TermExpression : public Expression {
   public:
   static constexpr ExpressionClass cType = ExpressionClass::TERM;
   explicit TermExpression(std::shared_ptr<Term> term) : Expression(cType, ExpressionType::VALUE), term(std::move(term)) {}

   std::shared_ptr<Term> term;
};

class ConjunctionExpression : public Expression {
   public:
   static constexpr ExpressionClass cType = ExpressionClass::CONJUNCTION;
   ConjunctionExpression(ExpressionType type, std::vector<std::shared_ptr<Expression>> children) : Expression(cType, type), children(std::move(children)) {}

   std::vector<std::shared_ptr<Expression>> children;
};

class ComparisonExpression : public Expression {
   public:
   static constexpr ExpressionClass cType = ExpressionClass::COMPARISON;
   ComparisonExpression(ExpressionType type, std::shared_ptr<Expression> left, std::shared_ptr<Expression> right) : Expression(cType, type), left(std::move(left)), right(std::move(right)) {}

   std::shared_ptr<Expression> left;
   std::shared_ptr<Expression> right;
};

class OperatorExpression : public Expression {
   public:
   static constexpr ExpressionClass cType = ExpressionClass::OPERATOR;
   OperatorExpression(ExpressionType type, std::vector<std::shared_ptr<Expression>> children) : Expression(cType, type), children(std::move(children)) {}

   std::vector<std::shared_ptr<Expression>> children;
};

class FunctionExpression : public Expression {
   public:
   static constexpr ExpressionClass cType = ExpressionClass::FUNCTION;
   FunctionExpression(std::string builtinName, std::shared_ptr<Term> iri, std::vector<std::shared_ptr<Expression>> arguments)
      : Expression(cType, ExpressionType::FUNCTION), builtinName(std::move(builtinName)), iri(std::move(iri)), arguments(std::move(arguments)) {}

   bool isBuiltin() const { return !iri; }

   std::string builtinName;
   std::shared_ptr<Term> iri;
   std::vector<std::shared_ptr<Expression>> arguments;
};

enum class AggregateType : uint8_t {
   COUNT,
   SUM,
   MIN,
   MAX,
   AVG,
   SAMPLE,
   GROUP_CONCAT,
};

class AggregateExpression : public Expression {
   public:
   static constexpr ExpressionClass cType = ExpressionClass::AGGREGATE;
   AggregateExpression(AggregateType aggregateType, bool distinct, std::shared_ptr<Expression> argument)
      : Expression(cType, ExpressionType::AGGREGATE), aggregateType(aggregateType), distinct(distinct), argument(std::move(argument)) {}

   AggregateType aggregateType;
   bool distinct;
   std::shared_ptr<Expression> argument;
   std::optional<std::string> separator;
};

} // namespace gengodb::sparql::ast

#endif // GENGODB_COMPILER_FRONTEND_SPARQL_AST_EXPRESSION_H
