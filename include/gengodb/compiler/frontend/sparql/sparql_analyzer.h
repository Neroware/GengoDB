#ifndef GENGODB_COMPILER_FRONTEND_SPARQL_SPARQL_ANALYZER_H
#define GENGODB_COMPILER_FRONTEND_SPARQL_SPARQL_ANALYZER_H

#include "gengodb/compiler/frontend/sparql/ast/bound/bound_pattern.h"
#include "gengodb/compiler/frontend/sparql/ast/query_node.h"
#include "gengodb/compiler/frontend/sparql/sparql_context.h"

#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

namespace gengodb::sparql {

// Short, MLIR-identifier-safe catalog alias of a graph IRI (file://.../coffee.ttl#rdf -> coffee).
std::string uriAlias(const std::string& uri);

/**
 * Binds a canonical query (see SparqlCanonicalizer) to columns (the counterpart of LingoDB's SQLQueryAnalyzer):
 *
 * - The first occurrence of a variable (in canonical order) defines its column, all later occurrences refer
 *   to it, also inside of nested and OPTIONAL group graph patterns.
 * - Every UNION branch defines the variables it binds first in a column scope of its own; the branches are
 *   merged left-deep into new columns, which are nullable if only some branches bind the variable.
 * - FILTERs see the variables bound by their group, the FILTERs of an OPTIONAL group additionally those
 *   bound by the preceding elements of the enclosing group. BIND sees the preceding elements of its group.
 *   Variables that are not visible evaluate to the unbound term.
 *
 * Violations of static rules raise a SparqlSemanticError, unsupported constructs a SparqlUnsupportedError.
 */
class SparqlAnalyzer {
   public:
   explicit SparqlAnalyzer(std::string defaultGraph);

   std::shared_ptr<ast::BoundQuery> analyze(const ast::QueryNode& query);

   private:
   struct GroupState {
      // variables bound by the elements of the analyzed group
      std::set<std::string> bound;
      // variables which are bound in every solution
      std::set<std::string> certain;
      // variables of the enclosing group visible to the FILTERs of an OPTIONAL group
      std::set<std::string> outer;
   };

   std::shared_ptr<ast::BoundGroup> analyzeGroup(const ast::GroupGraphPattern& group, ast::GroupKind kind, const location& loc, std::set<std::string> outer);
   void analyzeTriple(const ast::TriplePattern& triple, ast::BoundGroup& group);
   std::shared_ptr<ast::BoundUnion> analyzeUnion(const ast::UnionGraphPattern& unionPattern);
   std::shared_ptr<ast::BoundExtend> analyzeBind(const ast::BindPattern& bind);
   std::shared_ptr<ast::BoundFilter> analyzeFilter(const ast::FilterPattern& filter);
   ast::BoundTerm bindTerm(const ast::Term& term);
   std::shared_ptr<ast::GraphReference> graphOf(const ast::TriplePattern& triple);
   std::shared_ptr<ast::GraphReference> registerGraph(const std::string& iri);
   VariableMapping resolve(const ast::Expression& expression, const std::set<std::string>& visible, bool all);
   std::shared_ptr<VariableReference> boundVariable(const std::string& name, const location& loc, const std::string& clause);
   void analyzeSolutionModifiers(const ast::SelectQuery& select, ast::BoundQuery& result);

   SparqlContext context;
   std::string defaultGraph;
   std::string variableScope;
   std::vector<GroupState> groups;
   std::map<std::string, std::shared_ptr<ast::GraphReference>> graphsByIri;
   std::vector<std::shared_ptr<ast::GraphReference>> graphs;
};

} // namespace gengodb::sparql

#endif // GENGODB_COMPILER_FRONTEND_SPARQL_SPARQL_ANALYZER_H
