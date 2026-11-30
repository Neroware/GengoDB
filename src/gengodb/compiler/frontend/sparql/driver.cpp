#include "gengodb/compiler/frontend/sparql/driver.h"

#include <fstream>
#include <sstream>
#include <stdexcept>

namespace gengodb::sparql {

SparqlDriver::SparqlDriver()
   : traceScanning(false), traceParsing(false) {}

int SparqlDriver::parse(const std::string& f, bool isFile) {
    // file = f;
    // location.initialize(&file);
    // scanBegin(isFile);
    // SparqlParser parse(*this);
    // parse.set_debug_level(traceParsing);
    // int res = parse();
    // scanEnd();
    // return res;
    return 0;
}

} // namespace gengodb::sparql
