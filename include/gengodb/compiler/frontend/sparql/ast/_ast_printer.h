#ifndef GENGODB_COMPILER_FRONTEND_SPARQL_AST_AST_PRINTER_H
#define GENGODB_COMPILER_FRONTEND_SPARQL_AST_AST_PRINTER_H

// (!) Only for testing purposes!

#include "gengodb/compiler/frontend/sparql/ast/ast_node.h"

#include <string>

namespace gengodb::sparql::ast {

std::string dump(const AstNode& node);

} // namespace gengodb::sparql::ast

#endif // GENGODB_COMPILER_FRONTEND_SPARQL_AST_AST_PRINTER_H
