#ifndef GENGODB_COMPILER_FRONTEND_SPARQL_DRIVER_H
#define GENGODB_COMPILER_FRONTEND_SPARQL_DRIVER_H

#include "gengodb/compiler/frontend/sparql/ast/query_node.h"
#include "gengodb/compiler/frontend/sparql/generated/sparql_parser.hpp"
#include "gengodb/compiler/frontend/sparql/node_factory.h"

#include <memory>
#include <string>

// #define SPARQL_YY_DECL \
//    lingodb::parser::symbol_type sparql_yylex(gengodb::sparql::SparqlDriver& drv)
// // ... and declare it for the SPARQL parser's sake.
// SPARQL_YY_DECL;

namespace gengodb::sparql {

class SparqlDriver {
    public:
    SparqlDriver();
    ~SparqlDriver() {
    };
    std::shared_ptr<ast::QueryNode> result;
    int parse(const std::string& f, bool isFile);
    void scanBegin(bool isFile);
    void scanEnd();
    location location;
    std::string file;
    bool traceScanning;
    bool traceParsing;
    ast::NodeFactory nf;
};

} // namespace gengodb::sparql

#endif // GENGODB_COMPILER_FRONTEND_SPARQL_DRIVER_H
