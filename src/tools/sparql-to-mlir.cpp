#include "features.h"
#include "gengodb/compiler/frontend/SparqlMLIRTranslator.h"
#include "gengodb/compiler/frontend/sparql/sparql_mlir_translator.h"

#include "llvm/Support/raw_ostream.h"

#include <fstream>
#include <iostream>
#include <sstream>
#include <string>

constexpr const char* DEFAULT_GRAPH = "gengodb://sparql/settings/defaultGraph#rdf";

int main(int argc, char** argv) {
   if (argc == 2 && std::string(argv[1]) == "--features") {
      printFeatures();
      return 0;
   }
   enum class Mode { Algebra, Dump } mode = Mode::Algebra;
   std::string file;
   for (int i = 1; i < argc; ++i) {
      std::string arg = argv[i];
      if (arg == "--dump") {
         mode = Mode::Dump;
      } else if (file.empty()) {
         file = arg;
      } else {
         file.clear();
         break;
      }
   }
   if (file.empty()) {
      std::cerr << "USAGE: sparql-to-mlir [--dump] <query.sparql>" << std::endl;
      return 1;
   }
   std::ifstream istream{file};
   if (!istream) {
      std::cerr << "Cannot open: " << file << std::endl;
      return 1;
   }
   std::stringstream buf;
   buf << istream.rdbuf();
   try {
      switch (mode) {
         case Mode::Algebra:
            gengodb::sparql::translateSparqlAlgebraToMLIR(buf.str(), llvm::outs(), DEFAULT_GRAPH);
            break;
         case Mode::Dump:
            llvm::outs() << gengodb::sparql::algebra::dump(*gengodb::sparql::buildSparqlAlgebra(buf.str(), DEFAULT_GRAPH)) << "\n";
            break;
      }
   } catch (const std::exception& e) {
      std::cerr << "Error: " << e.what() << std::endl;
      return 1;
   }
   return 0;
}
