#ifndef GENGODB_COMPILER_FRONTEND_SPARQL_TERM_RESOLVER_H
#define GENGODB_COMPILER_FRONTEND_SPARQL_TERM_RESOLVER_H

#include "gengodb/compiler/frontend/sparql/ast/query_node.h"
#include "gengodb/compiler/frontend/sparql/ast/term.h"

#include <string>
#include <unordered_map>

namespace gengodb::sparql {

// Resolves the IRIs of a query against its prologue
class TermResolver {
   public:
   explicit TermResolver(const ast::Prologue* prologue);

   std::string resolveIri(const ast::Term& term) const;
   static bool isIri(const ast::Term& term) {
      return term.termType == ast::TermType::IRI || term.termType == ast::TermType::PREFIXED_NAME;
   }

   private:
   std::string resolveRelative(const std::string& iri) const;

   std::string base;
   std::unordered_map<std::string, std::string> prefixes;
};

} // namespace gengodb::sparql

#endif // GENGODB_COMPILER_FRONTEND_SPARQL_TERM_RESOLVER_H
