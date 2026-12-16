#include "gengodb/compiler/frontend/sparql/sparql_context.h"

#include <algorithm>
#include <cassert>

namespace gengodb::sparql {

SparqlContext::SparqlContext() {
    resolverScopes.emplace_back();
}

std::shared_ptr<VariableReference> SparqlContext::lookup(const std::string& name) const {
    for (auto it = resolverScopes.rbegin(); it != resolverScopes.rend(); ++it) {
        if (auto found = it->variables.find(name); found != it->variables.end()) 
            return found->second;
    }
    return nullptr;
}

void SparqlContext::define(std::shared_ptr<VariableReference> variable) {
    auto& scope = resolverScopes.back();
    auto name = variable->name;
    if (!scope.variables.count(name)) 
        scope.order.push_back(name);
    scope.variables[name] = std::move(variable);
}

std::vector<std::shared_ptr<VariableReference>> SparqlContext::definedVariables() const {
    std::vector<std::shared_ptr<VariableReference>> result;
    for (const auto& scope : resolverScopes) {
        for (const auto& name : scope.order) {
            auto variable = lookup(name);
            if (std::find(result.begin(), result.end(), variable) == result.end()) 
                result.push_back(std::move(variable));
        }
    }
    return result;
}

void SparqlContext::pushResolverScope() {
    resolverScopes.emplace_back();
}

SparqlContext::ResolverScope SparqlContext::popResolverScope() {
    assert(resolverScopes.size() > 1 && "cannot pop the query's resolver scope");
    ResolverScope scope = std::move(resolverScopes.back());
    resolverScopes.pop_back();
    return scope;
}

std::string SparqlContext::getUniqueScope(const std::string& base) {
    if (!scopeUnifier.count(base)) {
        scopeUnifier[base] = 0;
        return base;
    }
    std::string candidate;
    do {
        candidate = base + "_u_" + std::to_string(++scopeUnifier[base]);
    } while (scopeUnifier.count(candidate));
    return candidate;
}

} // namespace gengodb::sparql
