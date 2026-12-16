#ifndef GENGODB_COMPILER_FRONTEND_SPARQL_SPARQL_SYNTAX_ERROR_H
#define GENGODB_COMPILER_FRONTEND_SPARQL_SPARQL_SYNTAX_ERROR_H

#include "gengodb/compiler/frontend/sparql/generated/location.hh"

#include <stdexcept>

namespace gengodb::sparql {

class SparqlFrontendError : public std::runtime_error {
   public:
   SparqlFrontendError(const std::string& message, const location& loc);

   const location& getLocation() const { return loc; }
   const std::string& getMessage() const { return message; }

   private:
   std::string message;
   location loc;
};

class SparqlSyntaxError : public SparqlFrontendError {
   public:
   using SparqlFrontendError::SparqlFrontendError;
};

class SparqlSemanticError : public SparqlFrontendError {
   public:
   using SparqlFrontendError::SparqlFrontendError;
};

class SparqlUnsupportedError : public SparqlFrontendError {
   public:
   using SparqlFrontendError::SparqlFrontendError;
};

} // namespace gengodb::sparql

#endif // GENGODB_COMPILER_FRONTEND_SPARQL_SPARQL_SYNTAX_ERROR_H
