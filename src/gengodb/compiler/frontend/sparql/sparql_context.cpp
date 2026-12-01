#include "gengodb/compiler/frontend/sparql/sparql_context.h"

namespace gengodb::sparql {

std::string SparqlContext::getUniqueScope(const std::string& base) {
    auto it = scopeUnifier.find(base);
    if (it == scopeUnifier.end()) {
        scopeUnifier[base] = 0;
        return base;
    }
    std::string candidate;
    do {
        it->second += 1;
        candidate = base + "_u_" + std::to_string(it->second);
    } while (scopeUnifier.contains(candidate));
    return candidate;
}

std::string SparqlContext::getFreshVariable(std::string name) {
    while (usedVariables.contains(name)) name = "_" + name;
    usedVariables.insert(name);
    return name;
}

} // namespace gengodb::sparql
