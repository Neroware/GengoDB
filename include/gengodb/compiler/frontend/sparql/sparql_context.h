#ifndef GENGODB_COMPILER_FRONTEND_SPARQL_SPARQL_CONTEXT_H
#define GENGODB_COMPILER_FRONTEND_SPARQL_SPARQL_CONTEXT_H

#include "gengodb/compiler/frontend/sparql/variable.h"

#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace gengodb::sparql {

class SparqlContext {
    public:
    struct ResolverScope {
        std::unordered_map<std::string, std::shared_ptr<VariableReference>> variables;
        std::vector<std::string> order;
    };

    SparqlContext();

    std::shared_ptr<VariableReference> lookup(const std::string& name) const;
    void define(std::shared_ptr<VariableReference> variable);
    std::vector<std::shared_ptr<VariableReference>> definedVariables() const;

    void pushResolverScope();
    ResolverScope popResolverScope();

    std::string getUniqueScope(const std::string& base);

    private:
    std::vector<ResolverScope> resolverScopes;
    std::unordered_map<std::string, size_t> scopeUnifier;
};

} // namespace gengodb::sparql

#endif // GENGODB_COMPILER_FRONTEND_SPARQL_SPARQL_CONTEXT_H
