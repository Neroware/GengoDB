#ifndef GENGODB_COMPILER_FRONTEND_SPARQL_SPARQL_ANALYZER_H
#define GENGODB_COMPILER_FRONTEND_SPARQL_SPARQL_ANALYZER_H

#include "gengodb/compiler/frontend/sparql/ast/bound/bound_algebra.h"
#include "gengodb/compiler/frontend/sparql/ast/query_node.h"
#include "gengodb/compiler/frontend/sparql/sparql_context.h"

#include <memory>
#include <string>

namespace gengodb::sparql {

class SparqlAnalyzer {
   public:
   explicit SparqlAnalyzer(std::string defaultGraph) : context(std::move(defaultGraph)) {}

   std::shared_ptr<algebra::Node> analyze(const std::shared_ptr<ast::QueryNode>& query);

   private:
   SparqlContext context;
};

} // namespace gengodb::sparql

#endif // GENGODB_COMPILER_FRONTEND_SPARQL_SPARQL_ANALYZER_H
