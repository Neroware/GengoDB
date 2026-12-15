#ifndef GENGODB_COMPILER_FRONTEND_SPARQL_EXPRESSION_TRANSLATOR_H
#define GENGODB_COMPILER_FRONTEND_SPARQL_EXPRESSION_TRANSLATOR_H

#include "gengodb/compiler/frontend/sparql/ast/expression.h"
#include "gengodb/compiler/frontend/sparql/term_resolver.h"
#include "lingodb/compiler/Dialect/TupleStream/TupleStreamOps.h"

#include "mlir/IR/Builders.h"

#include <functional>
#include <optional>
#include <string>

namespace gengodb::sparql {

class ExpressionTranslator {
   public:
   using VariableLookup = std::function<std::optional<lingodb::compiler::dialect::tuples::ColumnRefAttr>(const std::string& name)>;

   ExpressionTranslator(mlir::OpBuilder& builder, const TermResolver& terms, VariableLookup lookup);

   // A FILTER constraint (!db.nullable<i1>)
   mlir::Value translateConstraint(const ast::Expression& expr, mlir::Value tuple);
   // A BIND expression (!db.nullable<!variant.variant>, null if the value is unbound)
   mlir::Value translateBindValue(const ast::Expression& expr, mlir::Value tuple);
   // A non-nullable value expression, e.g. for ORDER BY (!variant.variant)
   mlir::Value translateValue(const ast::Expression& expr, mlir::Value tuple);

   private:
   mlir::Value translateTermValue(const ast::Term& term, mlir::Value tuple);
   mlir::Value translateLiteral(const ast::Literal& literal);
   mlir::Value translateCast(const ast::FunctionExpression& call, mlir::Value tuple);
   mlir::Value translateBuiltinPredicate(const ast::FunctionExpression& call, mlir::Value tuple);
   mlir::Value readVariable(lingodb::compiler::dialect::tuples::ColumnRefAttr ref, mlir::Value tuple, mlir::Location loc);
   mlir::Value unboundTerm(mlir::Location loc);
   mlir::Location loc(const ast::AstNode& node);

   mlir::OpBuilder& builder;
   const TermResolver& terms;
   VariableLookup lookup;
};

} // namespace gengodb::sparql

#endif // GENGODB_COMPILER_FRONTEND_SPARQL_EXPRESSION_TRANSLATOR_H
