#ifndef GENGODB_COMPILER_FRONTEND_SPARQL_SPARQL_CONTEXT_H
#define GENGODB_COMPILER_FRONTEND_SPARQL_SPARQL_CONTEXT_H

#include <set>
#include <string>
#include <unordered_map>

namespace gengodb::sparql {

class SparqlContext {
   public:
   explicit SparqlContext(std::string defaultGraph) : defaultGraph(std::move(defaultGraph)) {}

   std::string getUniqueScope(const std::string& base);
   std::string getFreshVariable(std::string name);

   std::string defaultGraph;
   std::string baseIri;
   std::unordered_map<std::string, std::string> prefixes;
   std::set<std::string> usedVariables;

   private:
   std::unordered_map<std::string, size_t> scopeUnifier;
};

} // namespace gengodb::sparql

#endif // GENGODB_COMPILER_FRONTEND_SPARQL_SPARQL_CONTEXT_H
