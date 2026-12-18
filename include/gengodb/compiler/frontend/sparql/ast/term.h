#ifndef GENGODB_COMPILER_FRONTEND_SPARQL_AST_TERM_H
#define GENGODB_COMPILER_FRONTEND_SPARQL_AST_TERM_H

#include "gengodb/compiler/frontend/sparql/ast/ast_node.h"

#include <memory>
#include <string>

namespace gengodb::sparql::ast {

enum class TermType : uint8_t {
   VARIABLE,
   IRI,
   PREFIXED_NAME,
   BLANK_NODE,
   LITERAL,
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

class BlankNode : public Term {
   public:
   static constexpr TermType cType = TermType::BLANK_NODE;
   BlankNode(std::string label, bool anonymous) : Term(cType), label(std::move(label)), anonymous(anonymous) {}

   std::string label;
   bool anonymous;
};

enum class LiteralType : uint8_t {
   STRING,
   LANG_STRING,
   TYPED,
   INTEGER,
   DECIMAL,
   DOUBLE,
   BOOLEAN,
};

class Literal : public Term {
   public:
   static constexpr TermType cType = TermType::LITERAL;
   Literal(LiteralType literalType, std::string lexicalForm) : Term(cType), literalType(literalType), lexicalForm(std::move(lexicalForm)) {}

   LiteralType literalType;
   std::string lexicalForm;
   std::string langTag;
   std::shared_ptr<Term> datatype;
};

inline constexpr const char* kRdfTypeIri = "http://www.w3.org/1999/02/22-rdf-syntax-ns#type";
inline constexpr const char* kFuzzyRdfNamespace = "https://www.forsocialrobots.de/ontologies/fuzzy-rdf-syntax-ns.rdf#";
inline constexpr const char* kProductTNormIri = "https://www.forsocialrobots.de/ontologies/fuzzy-rdf-syntax-ns.rdf#ProductNorm";

} // namespace gengodb::sparql::ast

#endif // GENGODB_COMPILER_FRONTEND_SPARQL_AST_TERM_H
