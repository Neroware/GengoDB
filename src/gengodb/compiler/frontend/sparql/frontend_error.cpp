#include "gengodb/compiler/frontend/sparql/frontend_error.h"

namespace gengodb::sparql {
namespace {
std::string render(const std::string& message, const location& loc) {
    return std::to_string(loc.begin.line) + ":" + std::to_string(loc.begin.column) + ": " + message;
}
} // namespace

SparqlSyntaxError::SparqlSyntaxError(const std::string& message, const location& loc)
    : std::runtime_error(render(message, loc)), message(message), loc(loc) {}

SparqlSemanticError::SparqlSemanticError(const std::string& message, const location& loc)
    : std::runtime_error(render(message, loc)), loc(loc) {}

SparqlUnsupportedError::SparqlUnsupportedError(const std::string& message, const location& loc)
    : ::sparql::UnsupportedFeatureError(render(message, loc)), loc(loc) {}

} // namespace gengodb::sparql
