#ifndef GENGODB_COMPILER_FRONTEND_SPARQL_SPARQL_SYNTAX_ERROR_H
#define GENGODB_COMPILER_FRONTEND_SPARQL_SPARQL_SYNTAX_ERROR_H

#include "gengodb/compiler/frontend/SparqlErrors.h"
#include "gengodb/compiler/frontend/sparql/generated/location.hh"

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

class SparqlSemanticError : public std::runtime_error {
   public:
   SparqlSemanticError(const std::string& message, const location& loc);

   const location& getLocation() const { return loc; }

   private:
   location loc;
};

class SparqlUnsupportedError : public ::sparql::UnsupportedFeatureError {
   public:
   SparqlUnsupportedError(const std::string& message, const location& loc);

   const location& getLocation() const { return loc; }

   private:
   location loc;
};

} // namespace gengodb::sparql

#endif // GENGODB_COMPILER_FRONTEND_SPARQL_SPARQL_SYNTAX_ERROR_H
