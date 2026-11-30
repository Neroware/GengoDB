#ifndef GENGODB_COMPILER_FRONTEND_SPARQL_AST_TERM_H
#define GENGODB_COMPILER_FRONTEND_SPARQL_AST_TERM_H

#include "gengodb/compiler/frontend/sparql/ast/ast_node.h"

#include <string>

namespace gengodb::sparql::ast {

enum class TermType : uint8_t {
   VARIABLE,
   IRI,
   PREFIXED_NAME,
};

class Term : public AstNode {
   public:
   explicit Term(TermType termType) : AstNode(NodeType::TERM), termType(termType) {}

   TermType termType;
};

class Variable : public Term {
   public:
   static constexpr TermType cType = TermType::VARIABLE;
   explicit Variable(std::string name) : Term(cType), name(std::move(name)) {}

   std::string name;
};

class Iri : public Term {
   public:
   static constexpr TermType cType = TermType::IRI;
   explicit Iri(std::string iri) : Term(cType), iri(std::move(iri)) {}

   std::string iri;
};

class PrefixedName : public Term {
   public:
   static constexpr TermType cType = TermType::PREFIXED_NAME;
   PrefixedName(std::string prefix, std::string local) : Term(cType), prefix(std::move(prefix)), local(std::move(local)) {}

   std::string prefix;
   std::string local;
};

inline constexpr const char* kRdfTypeIri = "http://www.w3.org/1999/02/22-rdf-syntax-ns#type";

} // namespace gengodb::sparql::ast

#endif // GENGODB_COMPILER_FRONTEND_SPARQL_AST_TERM_H
