#ifndef GENGODB_COMPILER_FRONTEND_SPARQL_SPARQL_ANALYZER_H
#define GENGODB_COMPILER_FRONTEND_SPARQL_SPARQL_ANALYZER_H

#include "gengodb/compiler/frontend/sparql/ast/bound/bound_pattern.h"
#include "gengodb/compiler/frontend/sparql/ast/query_node.h"
#include "gengodb/compiler/frontend/sparql/dataset.h"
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
 *   merged left-deep into new columns, which are unbound for the branches that do not bind the variable.
 * - FILTERs see the variables bound by their group, the FILTERs of an OPTIONAL group additionally those
 *   bound by the preceding elements of the enclosing group. BIND sees the preceding elements of its group.
 *   Variables that are not visible evaluate to the unbound term.
 * - TRUTH ?t OF { P } binds the (hedged) truth degree of P to ?t, which must not be in scope yet and must not occur
 *   in P; TRUTH 0.5 OF { P } has a threshold in [0, 1] instead.
 *   TRUTH OF { P } has neither: its degree only contributes to the enclosing TRUTH OF block. The variables of P are visible in the enclosing
 *   group, FILTERs in P only see the variables of P. Only the builtin hedges and the product t-norm (the default) are supported, and P must not contain
 *   property paths.
 * - Aggregation (SPARQL 1.1 §18.2.4.1) happens if there is a GROUP BY, a HAVING or an aggregate in SELECT or
 *   ORDER BY. Afterwards only the group keys and the aggregates are in scope: projecting another variable, or
 *   using it in a SELECT expression, is an error (§11.4). Every aggregate is replaced by a reference to its
 *   result column; structurally equal aggregates (and aggregate arguments) share one column.
 * - HAVING sees the group keys and the aggregates, but not the SELECT expressions, which are evaluated after it
 *   (a SELECT alias is unbound in HAVING, also if it names an aggregate).
 * - SELECT expressions extend the solutions left to right, so a later one sees the earlier aliases; ORDER BY
 *   sees all of them.
 *
 * Violations of static rules raise a SparqlSemanticError, unsupported constructs a SparqlUnsupportedError.
 */
class SparqlAnalyzer {
   public:
   explicit SparqlAnalyzer(DatasetEnvironment environment);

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
   // projection and solution modifiers of a query
   struct SolutionModifier {
      // solution modifiers
      std::string name;
      // projectAll is SELECT * or DESCRIBE *
      bool projectAll;
      // projected values of the output relation
      std::vector<std::shared_ptr<ast::ProjectionItem>> projection;
   };

   std::shared_ptr<ast::BoundGroup> analyzeGroup(const ast::GroupGraphPattern& group, ast::GroupKind kind, const location& loc, std::set<std::string> outer);
   void analyzeTriple(const ast::TriplePattern& triple, ast::BoundGroup& group);
   std::shared_ptr<ast::BoundUnion> analyzeUnion(const ast::UnionGraphPattern& unionPattern);
   std::shared_ptr<ast::BoundTruth> analyzeTruth(const ast::TruthGraphPattern& truth);
   std::shared_ptr<ast::BoundExtend> analyzeBind(const ast::BindPattern& bind);
   std::shared_ptr<ast::BoundFilter> analyzeFilter(const ast::FilterPattern& filter);
   ast::BoundTerm bindTerm(const ast::Term& term);
   std::shared_ptr<ast::GraphReference> graphOf(const ast::TriplePattern& triple);
   std::shared_ptr<ast::GraphReference> registerGraph(const std::string& iri);
   VariableMapping resolve(const ast::Expression& expression, const std::set<std::string>& visible, bool all);

   void analyzeSolutionModifiers(const ast::QueryNode& query, const SolutionModifier& modifier, ast::BoundQuery& result);
   void analyzeDescribe(const ast::DescribeQuery& describe, ast::BoundQuery& result);
   void analyzeAsk(const ast::AskQuery& ask, ast::BoundQuery& result);
   std::shared_ptr<ast::BoundAggregation> analyzeGrouping(const ast::SolutionModifier& modifier, const location& loc, VariableMapping& visible);
   std::shared_ptr<VariableReference> computeArgument(ast::BoundAggregation& aggregation, const std::shared_ptr<ast::Expression>& expression, VariableKind kind, const std::string& prefix);
   std::shared_ptr<VariableReference> bindAggregate(ast::BoundAggregation& aggregation, const ast::AggregateExpression& aggregate);
   ast::BoundExpression bindExpression(const std::shared_ptr<ast::Expression>& expression, const VariableMapping& visible, ast::BoundAggregation* aggregation);

   SparqlContext context;
   DatasetEnvironment environment;
   std::string defaultGraph;
   std::string variableScope;
   std::string aggregationScope;
   std::vector<GroupState> groups;
   size_t truthDepth = 0;
   std::map<std::string, std::shared_ptr<ast::GraphReference>> graphsByIri;
   std::vector<std::shared_ptr<ast::GraphReference>> graphs;
};

} // namespace gengodb::sparql

#endif // GENGODB_COMPILER_FRONTEND_SPARQL_SPARQL_ANALYZER_H
