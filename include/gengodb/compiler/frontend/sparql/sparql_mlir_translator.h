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

// default graph IRI during a GengoDB session
constexpr const char* DEFAULT_RDF_GRAPH = "gengodb://sparql/settings/defaultGraph#rdf";

std::string uriAlias(const std::string& uri);
std::shared_ptr<algebra::Node> buildSparqlAlgebra(const std::string& query, const std::string& defaultGraph);
mlir::ModuleOp translateSparqlAlgebra(mlir::MLIRContext& context, const algebra::Node& root);
void translateSparqlAlgebraToMLIR(const std::string& query, llvm::raw_ostream& out, const std::string& defaultGraph);
std::string translateSparqlAlgebraToMLIRString(const std::string& query, const std::string& defaultGraph = DEFAULT_RDF_GRAPH);

} // namespace gengodb::sparql

#endif // GENGODB_COMPILER_FRONTEND_SPARQL_SPARQL_MLIR_TRANSLATOR_H
