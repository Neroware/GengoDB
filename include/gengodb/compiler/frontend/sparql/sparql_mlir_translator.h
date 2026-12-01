#ifndef GENGODB_COMPILER_FRONTEND_SPARQL_SPARQL_MLIR_TRANSLATOR_H
#define GENGODB_COMPILER_FRONTEND_SPARQL_SPARQL_MLIR_TRANSLATOR_H

#include "gengodb/compiler/frontend/sparql/ast/bound/bound_algebra.h"

#include "llvm/Support/raw_ostream.h"

#include <memory>
#include <string>

namespace mlir {
class MLIRContext;
class ModuleOp;
} // namespace mlir

namespace gengodb::sparql {

std::shared_ptr<algebra::Node> buildSparqlAlgebra(const std::string& query, const std::string& defaultGraph);
mlir::ModuleOp translateSparqlAlgebra(mlir::MLIRContext& context, const algebra::Node& root);
void translateSparqlAlgebraToMLIR(const std::string& query, llvm::raw_ostream& out, const std::string& defaultGraph);

} // namespace gengodb::sparql

#endif // GENGODB_COMPILER_FRONTEND_SPARQL_SPARQL_MLIR_TRANSLATOR_H
