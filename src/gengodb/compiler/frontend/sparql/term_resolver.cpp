#include "gengodb/compiler/frontend/sparql/term_resolver.h"

#include "gengodb/compiler/frontend/sparql/frontend_error.h"

#include <cctype>

namespace gengodb::sparql {
namespace {
// RFC 3986 scheme ::= ALPHA *( ALPHA / DIGIT / "+" / "-" / "." ) followed by ':'
bool hasScheme(const std::string& iri) {
    if (iri.empty() || !std::isalpha(static_cast<unsigned char>(iri.front()))) return false;
    for (char c : iri) {
        if (c == ':') return true;
        if (!std::isalnum(static_cast<unsigned char>(c)) && c != '+' && c != '-' && c != '.') return false;
    }
    return false;
}
} // namespace

TermResolver::TermResolver(const ast::Prologue* prologue) {
    if (!prologue) return;
    for (const auto& declaration : prologue->declarations) {
        if (declaration->nodeType == ast::NodeType::BASE_DECL) {
            base = resolveRelative(static_cast<const ast::BaseDecl&>(*declaration).iri);
        } else if (declaration->nodeType == ast::NodeType::PREFIX_DECL) {
            const auto& prefixDecl = static_cast<const ast::PrefixDecl&>(*declaration);
            prefixes[prefixDecl.prefix] = resolveRelative(prefixDecl.iri);
        }
    }
}

std::string TermResolver::resolveRelative(const std::string& iri) const {
   if (base.empty() || hasScheme(iri)) return iri;
   return base + iri;
}

std::string TermResolver::resolveIri(const ast::Term& term) const {
    switch (term.termType) {
        case ast::TermType::IRI:
            return resolveRelative(static_cast<const ast::Iri&>(term).iri);
        case ast::TermType::PREFIXED_NAME: {
            const auto& name = static_cast<const ast::PrefixedName&>(term);
            auto it = prefixes.find(name.prefix);
            if (it == prefixes.end()) throw SparqlSemanticError("undeclared prefix '" + name.prefix + ":'", term.loc);
            return it->second + name.local;
        }
        default:
            throw SparqlSemanticError("expected an IRI", term.loc);
    }
}

} // namespace gengodb::sparql
