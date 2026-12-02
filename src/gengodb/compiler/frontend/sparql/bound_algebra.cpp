#include "gengodb/compiler/frontend/sparql/ast/bound/bound_algebra.h"

#include <sstream>
#include <stdexcept>

namespace gengodb::sparql::algebra {

void VarMap::add(const std::string& name, VarRef ref) {
    for (auto& [existing, existingRef] : vars) {
        if (existing == name) {
            existingRef = std::move(ref);
            return;
        }
    }
    vars.emplace_back(name, std::move(ref));
}
const VarRef* VarMap::lookup(const std::string& name) const {
    for (const auto& [existing, ref] : vars) {
        if (existing == name) return &ref;
    }
    return nullptr;
}

const char* aggFnName(AggFn fn) {
    switch (fn) {
        case AggFn::COUNT: return "COUNT";
        case AggFn::SUM: return "SUM";
        case AggFn::AVG: return "AVG";
        case AggFn::MIN: return "MIN";
        case AggFn::MAX: return "MAX";
        case AggFn::SAMPLE: return "SAMPLE";
        case AggFn::GROUP_CONCAT: return "GROUP_CONCAT";
    }
    return "?";
}

std::string AggregateExpr::key() const {
    std::string k = std::string(aggFnName(fn)) + (distinct ? "|distinct|" : "|all|") + (arg ? exprKey(*arg) : std::string("*"));
    if (fn == AggFn::GROUP_CONCAT) k += "|sep:" + separator;
    return k;
}

namespace {
const char* compareName(CompareOp op) {
    switch (op) {
        case CompareOp::EQ: return "=";
        case CompareOp::NEQ: return "!=";
        case CompareOp::LT: return "<";
        case CompareOp::LTE: return "<=";
        case CompareOp::GT: return ">";
        case CompareOp::GTE: return ">=";
    }
    return "?";
}
const char* arithName(ArithOp op) {
    switch (op) {
        case ArithOp::ADD: return "+";
        case ArithOp::SUB: return "-";
        case ArithOp::MUL: return "*";
        case ArithOp::DIV: return "/";
    }
    return "?";
}
std::string lowerCase(std::string s) {
    for (auto& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}
} // namespace

std::string exprKey(const Expr& e) {
    switch (e.type) {
        case ExprType::VARIABLE: return "?" + static_cast<const VariableExpr&>(e).name;
        case ExprType::LITERAL: {
            const auto& l = static_cast<const LiteralExpr&>(e);
            return "lit(" + std::to_string(l.lexicalForm.size()) + ":" + l.lexicalForm + "^" + std::to_string(semantics::xsd::to_int32(l.xsdType)) + "^" + l.datatypeIri + ")";
        }
        case ExprType::NOT: return "not(" + exprKey(*static_cast<const NotExpr&>(e).operand) + ")";
        case ExprType::NEGATE: return "neg(" + exprKey(*static_cast<const NegateExpr&>(e).operand) + ")";
        case ExprType::AND:
        case ExprType::OR: {
            std::string k = e.type == ExprType::AND ? "and(" : "or(";
            for (const auto& o : static_cast<const ConjunctionExpr&>(e).operands) k += exprKey(*o) + ",";
            return k + ")";
        }
        case ExprType::COMPARE: {
            const auto& c = static_cast<const CompareExpr&>(e);
            return "cmp" + std::to_string(static_cast<int>(c.op)) + "(" + exprKey(*c.lhs) + "," + exprKey(*c.rhs) + ")";
        }
        case ExprType::ARITH: {
            const auto& a = static_cast<const ArithExpr&>(e);
            return "arith" + std::to_string(static_cast<int>(a.op)) + "(" + exprKey(*a.lhs) + "," + exprKey(*a.rhs) + ")";
        }
        case ExprType::FUNCTION: {
            const auto& f = static_cast<const FunctionExpr&>(e);
            std::string k = "fn:" + f.name + "(";
            for (const auto& o : f.args) k += exprKey(*o) + ",";
            return k + ")";
        }
        case ExprType::CAST: {
            const auto& c = static_cast<const CastExpr&>(e);
            std::string target = c.isLangCast ? "lang" : (c.targetType ? std::to_string(semantics::xsd::to_int32(*c.targetType)) : "str");
            return "cast:" + target + "(" + exprKey(*c.operand) + ")";
        }
        case ExprType::AGGREGATE: return "agg(" + static_cast<const AggregateExpr&>(e).key() + ")";
    }
    return "?";
}

std::string dump(const Expr& e) {
    switch (e.type) {
        case ExprType::VARIABLE: {
            const auto& v = static_cast<const VariableExpr&>(e);
            return "?" + v.name + (v.ref ? "" : "{unbound}");
        }
        case ExprType::LITERAL: {
            const auto& l = static_cast<const LiteralExpr&>(e);
            using semantics::xsd::Type;
            switch (l.xsdType) {
                case Type::AnyIRI: return "<" + l.lexicalForm + ">";
                case Type::String: return "\"" + l.lexicalForm + "\"";
                case Type::Integer:
                case Type::Decimal:
                case Type::Double:
                case Type::Boolean: return l.lexicalForm;
                case Type::AnyLiteralScalar: return "\"" + l.lexicalForm + "\"^^<" + l.datatypeIri + ">";
                default: return "\"" + l.lexicalForm + "\"^^xsd:" + semantics::xsd::to_string(l.xsdType);
            }
        }
        case ExprType::NOT: return "(! " + dump(*static_cast<const NotExpr&>(e).operand) + ")";
        case ExprType::NEGATE: return "(- " + dump(*static_cast<const NegateExpr&>(e).operand) + ")";
        case ExprType::AND:
        case ExprType::OR: {
            std::string s = e.type == ExprType::AND ? "(&&" : "(||";
            for (const auto& o : static_cast<const ConjunctionExpr&>(e).operands) s += " " + dump(*o);
            return s + ")";
        }
        case ExprType::COMPARE: {
            const auto& c = static_cast<const CompareExpr&>(e);
            return std::string("(") + compareName(c.op) + " " + dump(*c.lhs) + " " + dump(*c.rhs) + ")";
        }
        case ExprType::ARITH: {
            const auto& a = static_cast<const ArithExpr&>(e);
            return std::string("(") + arithName(a.op) + " " + dump(*a.lhs) + " " + dump(*a.rhs) + ")";
        }
        case ExprType::FUNCTION: {
            const auto& f = static_cast<const FunctionExpr&>(e);
            std::string s = "(" + lowerCase(f.name);
            for (const auto& o : f.args) s += " " + dump(*o);
            return s + ")";
        }
        case ExprType::CAST: {
            const auto& c = static_cast<const CastExpr&>(e);
            std::string name = c.isLangCast ? "lang" : (c.targetType ? "xsd:" + semantics::xsd::to_string(*c.targetType) : "str");
            return "(" + name + " " + dump(*c.operand) + ")";
        }
        case ExprType::AGGREGATE: {
            const auto& a = static_cast<const AggregateExpr&>(e);
            std::string s = "(" + lowerCase(aggFnName(a.fn)) + (a.distinct ? " distinct" : "");
            s += a.arg ? " " + dump(*a.arg) : std::string(" *");
            if (a.fn == AggFn::GROUP_CONCAT && a.separator != " ") s += " separator=\"" + a.separator + "\"";
            return s + ")";
        }
    }
    return "?";
}

namespace {
class Dumper {
    public:
    std::string run(const Node& node) {
        print(node, 0);
        return out.str();
    }

    private:
    std::ostringstream out;

    void line(int depth, const std::string& text) {
        if (out.tellp() > 0) out << "\n";
        out << std::string(2 * depth, ' ') << text;
    }
    static std::string slot(const Slot& s) {
        switch (s.kind) {
            case Slot::Kind::IRI: return "<" + s.value + ">";
            case Slot::Kind::BLANK_NODE: return "_:" + s.value;
            case Slot::Kind::VARIABLE: return "?" + s.value;
        }
        return "?";
    }
    static std::string vars(const std::vector<std::string>& names) {
        std::string s = "(";
        for (size_t i = 0; i < names.size(); i++) s += (i ? " ?" : "?") + names[i];
        return s + ")";
    }
    static std::string mapping(const BinaryNode& node) {
        std::string s = "[";
        for (size_t i = 0; i < node.mapping.size(); i++) {
            const auto& m = node.mapping[i];
            s += (i ? " ?" : "?") + m.name + "=" + m.out.str() + "(" + (m.left ? m.left->str() : "-") + "," + (m.right ? m.right->str() : "-") + ")";
        }
        return s + "]";
    }
    static std::string exprs(const std::vector<ExprPtr>& list) {
        if (list.size() == 1) return dump(*list.front());
        std::string s = "(exprlist";
        for (const auto& e : list) s += " " + dump(*e);
        return s + ")";
    }

    void print(const Node& node, int depth) {
        switch (node.type) {
            case AlgebraType::BGP: {
                const auto& bgp = static_cast<const BgpNode&>(node);
                line(depth, "(bgp " + bgp.scope + " <" + bgp.graphIri + ">");
                for (const auto& t : bgp.triples) {
                if (t.path) {
                    std::string preds;
                    for (size_t i = 0; i < t.path->iris.size(); i++) preds += (i ? "|<" : "<") + t.path->iris[i] + ">";
                    line(depth + 1, "(path " + slot(t.subject) + " (" + (t.path->inverse ? "^" : "") + preds + ")" + (t.path->minLength == 0 ? "*" : "+") + " " + slot(t.object) + ")");
                } else {
                    line(depth + 1, "(triple " + slot(t.subject) + " " + slot(t.predicate) + " " + slot(t.object) + ")");
                }
                }
                out << ")";
                return;
            }
            case AlgebraType::JOIN:
            case AlgebraType::LEFT_JOIN:
            case AlgebraType::UNION:
            case AlgebraType::MINUS: {
                const auto& bin = static_cast<const BinaryNode&>(node);
                const char* name = node.type == AlgebraType::JOIN ? "join" : node.type == AlgebraType::LEFT_JOIN ? "leftjoin" : node.type == AlgebraType::UNION ? "union" : "minus";
                line(depth, std::string("(") + name + (node.type == AlgebraType::MINUS ? "" : " " + mapping(bin)));
                print(*bin.left, depth + 1);
                print(*bin.right, depth + 1);
                if (bin.expr) line(depth + 1, dump(*bin.expr));
                out << ")";
                return;
            }
            case AlgebraType::FILTER: {
                const auto& filter = static_cast<const FilterNode&>(node);
                line(depth, std::string(filter.having ? "(having " : "(filter ") + exprs(filter.exprs));
                print(*filter.input, depth + 1);
                out << ")";
                return;
            }
            case AlgebraType::EXTEND: {
                const auto& extend = static_cast<const ExtendNode&>(node);
                line(depth, "(extend ((?" + extend.var + "=" + extend.out.str() + " " + dump(*extend.expr) + "))");
                print(*extend.input, depth + 1);
                out << ")";
                return;
            }
            case AlgebraType::UNIT: line(depth, "(table unit)"); return;
            case AlgebraType::GROUP: {
                const auto& group = static_cast<const GroupNode&>(node);
                std::string keys = "(";
                for (size_t i = 0; i < group.keys.size(); i++) {
                const auto& k = group.keys[i];
                keys += (i ? " " : "") + (k.expr ? "(?" + k.name + " " + dump(*k.expr) + ")" : "?" + k.name);
                }
                std::string aggs = "(";
                for (size_t i = 0; i < group.aggregates.size(); i++) {
                aggs += (i ? " (" : "(") + group.aggregateRefs[i].str() + " " + dump(*group.aggregates[i]) + ")";
                }
                line(depth, "(group " + keys + ") " + aggs + ")");
                print(*group.input, depth + 1);
                out << ")";
                return;
            }
            case AlgebraType::ORDER_BY: {
                const auto& order = static_cast<const OrderByNode&>(node);
                std::string keys = "(";
                for (size_t i = 0; i < order.keys.size(); i++) {
                keys += std::string(i ? " " : "") + (order.keys[i].descending ? "(desc " : "(asc ") + dump(*order.keys[i].expr) + ")";
                }
                line(depth, "(order " + keys + ")");
                print(*order.input, depth + 1);
                out << ")";
                return;
            }
            case AlgebraType::DISTINCT: {
                const auto& distinct = static_cast<const DistinctNode&>(node);
                line(depth, "(distinct " + vars(distinct.projection));
                print(*distinct.input, depth + 1);
                out << ")";
                return;
            }
            case AlgebraType::SLICE: {
                const auto& slice = static_cast<const SliceNode&>(node);
                line(depth, "(slice " + (slice.offset ? std::to_string(*slice.offset) : std::string("_")) + " " + (slice.limit ? std::to_string(*slice.limit) : std::string("_")));
                print(*slice.input, depth + 1);
                out << ")";
                return;
            }
            case AlgebraType::PROJECT: {
                const auto& project = static_cast<const ProjectNode&>(node);
                line(depth, "(project " + vars(project.projection));
                print(*project.input, depth + 1);
                out << ")";
                return;
            }
        }
        throw std::logic_error("dump: invalid AlgebraType");
    }
};
} // namespace

std::string dump(const Node& node) {
    return Dumper().run(node);
}

} // namespace gengodb::sparql::algebra
