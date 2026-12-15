// Parses a SPARQL query with the new flex/bison frontend and prints its AST as an S-expression.
//
// Usage: sparql-parse [--trace-lex] [--trace-parse] [--canonical] <query-file | ->
//   --canonical: print the AST after canonicalization (SparqlCanonicalizer)
//
// (!) Only for testing purposes, will be removed later...
#include "gengodb/compiler/frontend/sparql/ast/_ast_printer.h"
#include "gengodb/compiler/frontend/sparql/driver.h"
#include "gengodb/compiler/frontend/sparql/frontend_error.h"
#include "gengodb/compiler/frontend/sparql/sparql_canonicalizer.h"

#include <iostream>
#include <iterator>
#include <string>

int main(int argc, char** argv) {
   gengodb::sparql::SparqlDriver driver;
   std::string input;
   bool canonical = false;
   for (int i = 1; i < argc; ++i) {
      std::string arg = argv[i];
      if (arg == "--trace-lex") {
         driver.traceScanning = true;
      } else if (arg == "--trace-parse") {
         driver.traceParsing = true;
      } else if (arg == "--canonical") {
         canonical = true;
      } else if (input.empty()) {
         input = arg;
      } else {
         input.clear();
         break;
      }
   }
   if (input.empty()) {
      std::cerr << "usage: " << argv[0] << " [--trace-lex] [--trace-parse] [--canonical] <query-file | ->\n";
      return 2;
   }

   try {
      std::shared_ptr<gengodb::sparql::ast::QueryNode> query;
      if (input == "-") {
         std::string text{std::istreambuf_iterator<char>(std::cin), std::istreambuf_iterator<char>()};
         driver.parse(text, false);
         query = driver.result;
      } else {
         driver.parse(input, true);
         query = driver.result;
      }
      if (canonical) gengodb::sparql::SparqlCanonicalizer().canonicalize(*query);
      std::cout << gengodb::sparql::ast::dump(*query) << "\n";
      return 0;
   } catch (const gengodb::sparql::SparqlFrontendError& e) {
      std::cerr << (input == "-" ? "<stdin>" : input) << ":" << e.what() << "\n";
      return 1;
   } catch (const std::exception& e) {
      std::cerr << "error: " << e.what() << "\n";
      return 1;
   }
}
