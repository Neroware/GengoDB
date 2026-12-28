#ifndef GENGODB_COMPILER_FRONTEND_SPARQL_SPARQL_CANONICALIZER_H
#define GENGODB_COMPILER_FRONTEND_SPARQL_SPARQL_CANONICALIZER_H

#include "gengodb/compiler/frontend/sparql/ast/query_node.h"
#include "gengodb/compiler/frontend/sparql/dataset.h"
#include "gengodb/compiler/frontend/sparql/term_resolver.h"

#include <memory>
#include <unordered_map>

namespace gengodb::sparql {

/**
 * Rewrites a parsed query into its canonical form (the SPARQL counterpart of LingoDB's SQLCanonicalizer).
 * The canonicalization is purely syntactic: it does not resolve variables, that is done by the SparqlAnalyzer.
 *
 * Terms: IRIs and prefixed names are resolved against the prologue (only ast::Iri remains, also in
 * expressions and dataset clauses), anonymous blank nodes get unique labels.
 *
 * Property paths: `^p` becomes a triple with swapped subject and object; the only remaining paths are
 * `p+`, `p*`, `(p1|...|pn)+` and `(p1|...|pn)*` over distinct IRIs (inversions are applied to the triple).
 *
 * Group graph patterns are brought into the normal form
 *
 *    Group   := Segment* Filter*
 *    Segment := Triples? Sub* Barrier?        Sub := Group | Union        Barrier := Optional | Bind | Truth
 *
 * - All triple patterns between two barriers are inner-joined with each other and the sub-patterns of the
 *   segment, so they are merged into one leading triples block (join is commutative and associative).
 *   Nothing moves across an OPTIONAL, BIND or TRUTH OF, whose semantics depend on the preceding elements. A triple
 *   pattern is not moved in front of a sub-pattern that BINDs one of its variables either (the BIND has to
 *   define the variable): it starts a new segment instead.
 * - GRAPH <iri> { P } is removed: the triples of P carry their graph (TriplePattern::graph).
 *   If <iri> is not a named graph of the dataset, P is evaluated on the empty graph and joined with a triple
 *   that never matches, since GRAPH then has no solutions (SPARQL 1.1 §18.6), even for OPTIONAL, BIND or p*.
 * - A nested group without FILTER, OPTIONAL, BIND and TRUTH OF is inlined into its parent's segment.
 * - A group whose only element is a group is replaced by that group: { { P } } is { P } (except for the
 *   group of an OPTIONAL, whose FILTERs could otherwise see the variables of the enclosing group).
 * - TRUTH OF hedge? { P } without a variable or threshold only contributes its degree to an enclosing TRUTH OF
 *   block. Outside of such a block it has no effect and is replaced by the group { P }.
 * - Empty groups and OPTIONAL {} are removed (they are the identity of the join).
 * - FILTERs are moved to the end of their group (they constrain the whole group, SPARQL 1.1 §18.2.2.6),
 *   top-level conjunctions are split into one FILTER per conjunct.
 *
 * DESCRIBE: every target occurs once. WHERE {} is removed; only a query without variables among its targets may omit
 * the WHERE clause.
 *
 * Hedges: HEDGED(<iri>) with the IRI of a builtin hedge (frdf:Very, ...) becomes the builtin hedge, other hedge IRIs
 * are only resolved.
 *
 * Constructs that the GPM translation does not support raise a SparqlUnsupportedError.
 */
class SparqlCanonicalizer {
   public:
   void canonicalize(ast::QueryNode& query, const DatasetEnvironment& environment = {});

   private:
   std::shared_ptr<ast::GroupGraphPattern> canonicalizeGroup(const ast::GroupGraphPattern& group, const std::shared_ptr<ast::Term>& graph, bool flatten = true);
   std::shared_ptr<ast::GroupGraphPattern> canonicalizeMissingGraph(const ast::GroupGraphPattern& pattern);
   std::shared_ptr<ast::TriplePattern> canonicalizeTriple(const ast::TriplePattern& triple, const std::shared_ptr<ast::Term>& graph);
   std::shared_ptr<ast::Term> canonicalizeTerm(const std::shared_ptr<ast::Term>& term);
   void canonicalizeExpression(ast::Expression& expression);
   void splitConjunction(const std::shared_ptr<ast::Expression>& expression, const location& loc, std::vector<std::shared_ptr<ast::GraphPattern>>& filters);
   std::shared_ptr<ast::Hedge> canonicalizeHedge(const std::shared_ptr<ast::Hedge>& hedge);
   std::shared_ptr<ast::Iri> resolve(const ast::Term& term);
   void canonicalizeTargets(ast::DescribeQuery& describe);

   std::unique_ptr<TermResolver> terms;
   std::unordered_map<const ast::Term*, std::shared_ptr<ast::Term>> anonymousBlankNodes;
   std::optional<std::set<std::string>> namedGraphs;
   size_t truthDepth = 0;
};

bool isCanonical(const ast::GroupGraphPattern& group);

} // namespace gengodb::sparql

#endif // GENGODB_COMPILER_FRONTEND_SPARQL_SPARQL_CANONICALIZER_H
