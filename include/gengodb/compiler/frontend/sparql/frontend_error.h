#ifndef GENGODB_COMPILER_FRONTEND_SPARQL_SPARQL_SYNTAX_ERROR_H
#define GENGODB_COMPILER_FRONTEND_SPARQL_SPARQL_SYNTAX_ERROR_H

#include "gengodb/compiler/frontend/sparql/generated/sparql_location.hh"

#include <stdexcept>
#include <string>

namespace gengodb::sparql {

class SparqlSyntaxError : public std::runtime_error {
   public:
   SparqlSyntaxError(const std::string& message, const location& loc);

   const location& getLocation() const { return loc; }
   const std::string& getMessage() const { return message; }

   private:
   std::string message;
   location loc;
};

} // namespace gengodb::sparql

#endif // GENGODB_COMPILER_FRONTEND_SPARQL_SPARQL_SYNTAX_ERROR_H
