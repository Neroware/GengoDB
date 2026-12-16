#ifndef GENGODB_COMPILER_FRONTEND_SPARQL_SPARQL_MLIR_TRANSLATOR_H
#define GENGODB_COMPILER_FRONTEND_SPARQL_SPARQL_MLIR_TRANSLATOR_H

#include "gengodb/compiler/frontend/sparql/ast/bound/bound_pattern.h"
#include "gengodb/compiler/frontend/sparql/ast/query_node.h"

#include "mlir/IR/BuiltinOps.h"
#include "mlir/IR/OwningOpRef.h"

#include "llvm/Support/raw_ostream.h"

#include <string>

namespace mlir {
class MLIRContext;
} // namespace mlir

namespace gengodb::sparql {

inline constexpr const char* kDefaultRdfGraph = "gengodb://sparql/settings/defaultGraph#rdf";

void registerSparqlToGpmDialects(mlir::MLIRContext& context);
mlir::OwningOpRef<mlir::ModuleOp> translateToGpm(mlir::MLIRContext& context, const ast::BoundQuery& query);
mlir::OwningOpRef<mlir::ModuleOp> translateToGpm(mlir::MLIRContext& context, ast::QueryNode& query, const std::string& defaultGraph = kDefaultRdfGraph);
void translateSparqlToGpm(const std::string& query, llvm::raw_ostream& out, const std::string& defaultGraph = kDefaultRdfGraph);
std::string translateSparqlToGpmString(const std::string& query, const std::string& defaultGraph = kDefaultRdfGraph);

} // namespace gengodb::sparql

#endif // GENGODB_COMPILER_FRONTEND_SPARQL_SPARQL_MLIR_TRANSLATOR_H
