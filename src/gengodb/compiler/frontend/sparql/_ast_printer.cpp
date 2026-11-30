#include "gengodb/compiler/frontend/sparql/ast/_ast_printer.h"
#include "gengodb/compiler/frontend/sparql/ast/graph_pattern.h"
#include "gengodb/compiler/frontend/sparql/ast/query_node.h"
#include "gengodb/compiler/frontend/sparql/ast/term.h"

#include <stdexcept>

// (!) generated for testing purposes, will be removed later!

namespace gengodb::sparql::ast {
namespace {

std::string dumpTerm(const Term& term) {
    switch (term.termType) {
        case TermType::VARIABLE: return "?" + static_cast<const Variable&>(term).name;
        case TermType::IRI: return "<" + static_cast<const Iri&>(term).iri + ">";
        case TermType::PREFIXED_NAME: {
            const auto& name = static_cast<const PrefixedName&>(term);
            return name.prefix + ":" + name.local;
        }
    }
    throw std::logic_error("dump: invalid TermType");
}

std::string dumpQuery(const QueryNode& query) {
    switch (query.queryType) {
        case QueryType::SELECT: {
            const auto& select = static_cast<const SelectQuery&>(query);
            std::string result = "(select ";
            if (select.selectAll) {
                result += "*";
            } else {
                result += "(";
                for (size_t i = 0; i < select.projection.size(); ++i) {
                if (i > 0) result += " ";
                result += dumpTerm(*select.projection[i]);
                }
                result += ")";
            }
            if (select.prologue) result += " " + dump(*select.prologue);
            if (select.where) result += " " + dump(*select.where);
            return result + ")";
        }
    }
    throw std::logic_error("dump: invalid QueryType");
}

} // namespace

std::string dump(const AstNode& node) {
    switch (node.nodeType) {
        case NodeType::QUERY: return dumpQuery(static_cast<const QueryNode&>(node));
        case NodeType::PROLOGUE: {
            std::string result = "(prologue";
            for (const auto& decl : static_cast<const Prologue&>(node).prefixDecls) result += " " + dump(*decl);
            return result + ")";
        }
        case NodeType::PREFIX_DECL: {
            const auto& decl = static_cast<const PrefixDecl&>(node);
            return "(prefix " + decl.prefix + ": <" + decl.iri + ">)";
        }
        case NodeType::GROUP_GRAPH_PATTERN: {
            std::string result = "(group";
            for (const auto& element : static_cast<const GroupGraphPattern&>(node).elements) result += " " + dump(*element);
            return result + ")";
        }
        case NodeType::TRIPLES_BLOCK: {
            std::string result = "(triples";
            for (const auto& triple : static_cast<const TriplesBlock&>(node).triples) result += " " + dump(*triple);
            return result + ")";
        }
        case NodeType::TRIPLE_PATTERN: {
            const auto& triple = static_cast<const TriplePattern&>(node);
            return "(triple " + dumpTerm(*triple.subject) + " " + dumpTerm(*triple.predicate) + " " + dumpTerm(*triple.object) + ")";
        }
        case NodeType::TERM: return dumpTerm(static_cast<const Term&>(node));
    }
    throw std::logic_error("dump: invalid NodeType");
}

} // namespace gengodb::sparql::ast
