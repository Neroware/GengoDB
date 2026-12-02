#include "gengodb/compiler/frontend/sparql/sparql_analyzer.h"

#include "gengodb/compiler/frontend/sparql/frontend_error.h"

#include <rdf4cpp.hpp>

#include <algorithm>
#include <functional>
#include <set>

namespace gengodb::sparql {
namespace {
using namespace algebra;

class Canonicalizer {
    public:
    explicit Canonicalizer(SparqlContext& context) : context(context) {}

    void run(ast::QueryNode& query) {
        if (query.prologue) {
            for (const auto& decl : query.prologue->declarations) {
                if (decl->nodeType == ast::NodeType::BASE_DECL) {
                    context.baseIri = resolve(static_cast<ast::BaseDecl&>(*decl).iri);
                } else if (decl->nodeType == ast::NodeType::PREFIX_DECL) {
                    auto& prefix = static_cast<ast::PrefixDecl&>(*decl);
                    context.prefixes[prefix.prefix] = resolve(prefix.iri);
                }
            }
        }
        for (auto& dataset : query.datasetClauses) term(dataset->iri);
        if (query.where) group(*query.where);
        if (query.solutionModifier) {
            for (auto& g : query.solutionModifier->groupBy) {
                expression(g->expression);
                if (g->alias) context.usedVariables.insert(g->alias->name);
            }
            for (auto& h : query.solutionModifier->having) expression(h);
            for (auto& o : query.solutionModifier->orderBy) expression(o->expression);
        }
        if (query.queryType == ast::QueryType::SELECT) {
            for (auto& item : static_cast<ast::SelectQuery&>(query).projection) {
                context.usedVariables.insert(item->variable->name);
                if (item->expression) expression(item->expression);
            }
        } else {
            for (auto& target : static_cast<ast::DescribeQuery&>(query).targets) term(target);
        }
    }

    private:
    SparqlContext& context;

    std::string resolve(const std::string& iri) const {
        if (context.baseIri.empty() || iri.find(':') != std::string::npos) return iri;
        return context.baseIri + iri;
    }

    void term(std::shared_ptr<ast::Term>& t) {
        if (!t) return;
        switch (t->termType) {
            case ast::TermType::VARIABLE: context.usedVariables.insert(static_cast<ast::Variable&>(*t).name); return;
            case ast::TermType::IRI: {
                auto& iri = static_cast<ast::Iri&>(*t);
                iri.iri = resolve(iri.iri);
                return;
            }
            case ast::TermType::PREFIXED_NAME: {
                auto& pname = static_cast<ast::PrefixedName&>(*t);
                auto it = context.prefixes.find(pname.prefix);
                if (it == context.prefixes.end()) throw SparqlSemanticError("undeclared prefix '" + pname.prefix + ":'", t->loc);
                auto iri = std::make_shared<ast::Iri>(it->second + pname.local);
                iri->loc = t->loc;
                t = iri;
                return;
            }
            case ast::TermType::LITERAL: term(static_cast<ast::Literal&>(*t).datatype); return;
            case ast::TermType::BLANK_NODE: return;
        }
    }
    void path(ast::PropertyPath& p) {
        term(p.predicate);
        for (auto& child : p.children) path(*child);
    }
    void expression(const std::shared_ptr<ast::Expression>& e) {
        if (!e) return;
        switch (e->exprClass) {
            case ast::ExpressionClass::TERM: term(static_cast<ast::TermExpression&>(*e).term); return;
            case ast::ExpressionClass::CONJUNCTION:
                for (auto& c : static_cast<ast::ConjunctionExpression&>(*e).children) expression(c);
                return;
            case ast::ExpressionClass::COMPARISON: {
                auto& cmp = static_cast<ast::ComparisonExpression&>(*e);
                expression(cmp.left);
                expression(cmp.right);
                return;
            }
            case ast::ExpressionClass::OPERATOR:
                for (auto& c : static_cast<ast::OperatorExpression&>(*e).children) expression(c);
                return;
            case ast::ExpressionClass::FUNCTION: {
                auto& fn = static_cast<ast::FunctionExpression&>(*e);
                term(fn.iri);
                for (auto& a : fn.arguments) expression(a);
                return;
            }
            case ast::ExpressionClass::AGGREGATE: expression(static_cast<ast::AggregateExpression&>(*e).argument); return;
        }
    }
    void group(ast::GroupGraphPattern& g) {
        for (auto& element : g.elements) pattern(*element);
    }
    void pattern(ast::GraphPattern& p) {
        switch (p.patternType) {
            case ast::GraphPatternType::GROUP: group(static_cast<ast::GroupGraphPattern&>(p)); return;
            case ast::GraphPatternType::TRIPLES_BLOCK:
                for (auto& t : static_cast<ast::TriplesBlock&>(p).triples) {
                term(t->subject);
                term(t->predicate);
                if (t->path) path(*t->path);
                term(t->object);
                }
                return;
            case ast::GraphPatternType::OPTIONAL: group(*static_cast<ast::OptionalGraphPattern&>(p).pattern); return;
            case ast::GraphPatternType::MINUS: group(*static_cast<ast::MinusGraphPattern&>(p).pattern); return;
            case ast::GraphPatternType::UNION:
                for (auto& b : static_cast<ast::UnionGraphPattern&>(p).branches) group(*b);
                return;
            case ast::GraphPatternType::GRAPH: {
                auto& graph = static_cast<ast::GraphGraphPattern&>(p);
                term(graph.graph);
                group(*graph.pattern);
                return;
            }
            case ast::GraphPatternType::TRUTH: {
                auto& truth = static_cast<ast::TruthGraphPattern&>(p);
                term(truth.target);
                if (truth.hedge) term(truth.hedge->iri);
                term(truth.norm);
                group(*truth.pattern);
                return;
            }
            case ast::GraphPatternType::FILTER: expression(static_cast<ast::FilterPattern&>(p).constraint); return;
            case ast::GraphPatternType::BIND: {
                auto& bind = static_cast<ast::BindPattern&>(p);
                expression(bind.expression);
                context.usedVariables.insert(bind.variable->name);
                return;
            }
        }
    }
};

//===----------------------------------------------------------------------===//
// Expression binding
//===----------------------------------------------------------------------===//

semantics::xsd::Type foldCastTargetType(semantics::xsd::Type t) {
    using semantics::xsd::Type;
    if (t == Type::Integer) return Type::Long;
    if (t == Type::Decimal) return Type::Double;
    return t;
}
bool isSupportedCastTarget(semantics::xsd::Type t) {
    using semantics::xsd::Type;
    switch (t) {
        case Type::Boolean:
        case Type::Byte:
        case Type::Short:
        case Type::Int:
        case Type::Long:
        case Type::UnsignedByte:
        case Type::UnsignedShort:
        case Type::UnsignedInt:
        case Type::UnsignedLong:
        case Type::Float:
        case Type::Double:
            return true;
        default:
            return false;
    }
}

//Where an expression is evaluated and what it may contain.
struct ExprScope {
    const VarMap* vars;
    bool aggregatesAllowed = false;
    const VarMap* aggregateVars = nullptr;
    std::function<void(const std::shared_ptr<AggregateExpr>&)> onAggregate;
    std::string strictContext;
};

class ExpressionBinder {
    public:
    ExprPtr bind(const ast::Expression& e, const ExprScope& scope) {
        ExprPtr result = convert(e, scope);
        result->loc = e.loc;
        return result;
    }

    private:
    static std::string iriOf(const ast::Term& t) {
        if (t.termType != ast::TermType::IRI) throw SparqlSemanticError("expected an IRI", t.loc);
        return static_cast<const ast::Iri&>(t).iri;
    }

    ExprPtr literal(const ast::Literal& lit) {
        using semantics::xsd::Type;
        switch (lit.literalType) {
            case ast::LiteralType::STRING: return std::make_shared<LiteralExpr>(lit.lexicalForm, Type::String);
            case ast::LiteralType::LANG_STRING: throw SparqlUnsupportedError("language-tagged literals in expressions are not supported", lit.loc);
            case ast::LiteralType::INTEGER: return std::make_shared<LiteralExpr>(lit.lexicalForm, Type::Integer);
            case ast::LiteralType::DECIMAL: return std::make_shared<LiteralExpr>(lit.lexicalForm, Type::Decimal);
            case ast::LiteralType::DOUBLE: return std::make_shared<LiteralExpr>(lit.lexicalForm, Type::Double);
            case ast::LiteralType::BOOLEAN: return std::make_shared<LiteralExpr>(lit.lexicalForm, Type::Boolean);
            case ast::LiteralType::TYPED: {
                std::string datatype = iriOf(*lit.datatype);
                auto resolved = semantics::xsd::from_iri(rdf4cpp::IRI(datatype));
                if (resolved == Type::AnyLiteralNode) {
                auto result = std::make_shared<LiteralExpr>(lit.lexicalForm, Type::AnyLiteralScalar);
                result->datatypeIri = datatype;
                return result;
                }
                return std::make_shared<LiteralExpr>(lit.lexicalForm, resolved);
            }
        }
        throw SparqlSemanticError("invalid literal", lit.loc);
    }

    ExprPtr variable(const std::string& name, const ExprScope& scope, const location& loc) {
        auto result = std::make_shared<VariableExpr>(name);
        if (const auto* ref = scope.vars->lookup(name)) {
            result->ref = *ref;
        } else if (!scope.strictContext.empty()) {
            throw SparqlSemanticError(scope.strictContext + " references ?" + name + ", which is not bound", loc);
        }
        return result;
    }

    std::vector<ExprPtr> convertAll(const std::vector<std::shared_ptr<ast::Expression>>& list, const ExprScope& scope) {
        std::vector<ExprPtr> result;
        for (const auto& e : list) result.push_back(bind(*e, scope));
        return result;
    }

    ExprPtr convert(const ast::Expression& e, const ExprScope& scope) {
        switch (e.exprClass) {
            case ast::ExpressionClass::TERM: {
                const auto& t = *static_cast<const ast::TermExpression&>(e).term;
                switch (t.termType) {
                case ast::TermType::VARIABLE: return variable(static_cast<const ast::Variable&>(t).name, scope, e.loc);
                case ast::TermType::IRI: return std::make_shared<LiteralExpr>(static_cast<const ast::Iri&>(t).iri, semantics::xsd::Type::AnyIRI);
                case ast::TermType::LITERAL: return literal(static_cast<const ast::Literal&>(t));
                default: throw SparqlUnsupportedError("unsupported term in expression", e.loc);
                }
            }
            case ast::ExpressionClass::CONJUNCTION: {
                const auto& c = static_cast<const ast::ConjunctionExpression&>(e);
                return std::make_shared<ConjunctionExpr>(c.type == ast::ExpressionType::CONJUNCTION_AND ? ExprType::AND : ExprType::OR, convertAll(c.children, scope));
            }
            case ast::ExpressionClass::COMPARISON: {
                const auto& c = static_cast<const ast::ComparisonExpression&>(e);
                CompareOp op;
                switch (c.type) {
                case ast::ExpressionType::COMPARE_EQUAL: op = CompareOp::EQ; break;
                case ast::ExpressionType::COMPARE_NOTEQUAL: op = CompareOp::NEQ; break;
                case ast::ExpressionType::COMPARE_LESSTHAN: op = CompareOp::LT; break;
                case ast::ExpressionType::COMPARE_LESSTHANOREQUALTO: op = CompareOp::LTE; break;
                case ast::ExpressionType::COMPARE_GREATERTHAN: op = CompareOp::GT; break;
                case ast::ExpressionType::COMPARE_GREATERTHANOREQUALTO: op = CompareOp::GTE; break;
                default: throw SparqlSemanticError("invalid comparison", e.loc);
                }
                return std::make_shared<CompareExpr>(op, bind(*c.left, scope), bind(*c.right, scope));
            }
            case ast::ExpressionClass::OPERATOR: {
                const auto& o = static_cast<const ast::OperatorExpression&>(e);
                switch (o.type) {
                case ast::ExpressionType::OPERATOR_PLUS: return std::make_shared<ArithExpr>(ArithOp::ADD, bind(*o.children[0], scope), bind(*o.children[1], scope));
                case ast::ExpressionType::OPERATOR_MINUS: return std::make_shared<ArithExpr>(ArithOp::SUB, bind(*o.children[0], scope), bind(*o.children[1], scope));
                case ast::ExpressionType::OPERATOR_TIMES: return std::make_shared<ArithExpr>(ArithOp::MUL, bind(*o.children[0], scope), bind(*o.children[1], scope));
                case ast::ExpressionType::OPERATOR_DIVIDE: return std::make_shared<ArithExpr>(ArithOp::DIV, bind(*o.children[0], scope), bind(*o.children[1], scope));
                case ast::ExpressionType::OPERATOR_NOT: return std::make_shared<NotExpr>(bind(*o.children[0], scope));
                case ast::ExpressionType::OPERATOR_UNARY_PLUS: return bind(*o.children[0], scope);
                case ast::ExpressionType::OPERATOR_UNARY_MINUS: return std::make_shared<NegateExpr>(bind(*o.children[0], scope));
                default: throw SparqlSemanticError("invalid operator", e.loc);
                }
            }
            case ast::ExpressionClass::FUNCTION: {
                const auto& f = static_cast<const ast::FunctionExpression&>(e);
                if (f.isBuiltin()) {
                if (f.builtinName == "STR" || f.builtinName == "LANG") {
                    if (f.arguments.size() != 1) throw SparqlSemanticError(f.builtinName + "() requires exactly one argument", e.loc);
                    return std::make_shared<CastExpr>(bind(*f.arguments[0], scope), std::nullopt, f.builtinName == "LANG");
                }
                return std::make_shared<FunctionExpr>(f.builtinName, convertAll(f.arguments, scope));
                }
                // xsd:T(e) constructor casts
                std::string iri = iriOf(*f.iri);
                std::string localName = iri;
                if (auto sep = localName.find_last_of("#/"); sep != std::string::npos) localName = localName.substr(sep + 1);
                auto resolved = semantics::xsd::from_string(localName);
                if (!resolved) throw SparqlUnsupportedError("Unsupported cast target datatype '" + iri + "'", e.loc);
                auto target = foldCastTargetType(*resolved);
                if (!isSupportedCastTarget(target)) {
                throw SparqlUnsupportedError("Unsupported xsd cast target '" + semantics::xsd::to_string(*resolved) +
                                                "' (only boolean/numeric xsd cast targets are currently supported; use STR() for string conversion)",
                                                e.loc);
                }
                if (f.arguments.size() != 1) throw SparqlSemanticError("cast <" + iri + ">() requires exactly one argument", e.loc);
                return std::make_shared<CastExpr>(bind(*f.arguments[0], scope), target, false);
            }
            case ast::ExpressionClass::AGGREGATE: {
                const auto& a = static_cast<const ast::AggregateExpression&>(e);
                AggFn fn;
                switch (a.aggregateType) {
                case ast::AggregateType::COUNT: fn = AggFn::COUNT; break;
                case ast::AggregateType::SUM: fn = AggFn::SUM; break;
                case ast::AggregateType::MIN: fn = AggFn::MIN; break;
                case ast::AggregateType::MAX: fn = AggFn::MAX; break;
                case ast::AggregateType::AVG: fn = AggFn::AVG; break;
                case ast::AggregateType::SAMPLE: fn = AggFn::SAMPLE; break;
                case ast::AggregateType::GROUP_CONCAT: fn = AggFn::GROUP_CONCAT; break;
                }
                if (!scope.aggregatesAllowed) {
                throw SparqlSemanticError(std::string("Aggregate ") + aggFnName(fn) + "() is only allowed in SELECT expressions, HAVING or ORDER BY (and cannot be nested)", e.loc);
                }
                ExprPtr arg;
                if (a.argument) {
                ExprScope argScope{scope.aggregateVars, false, nullptr, nullptr, std::string("Aggregate ") + aggFnName(fn) + "()"};
                arg = bind(*a.argument, argScope);
                }
                auto result = std::make_shared<AggregateExpr>(fn, a.distinct, std::move(arg));
                if (a.separator) result->separator = *a.separator;
                result->loc = e.loc;
                if (scope.onAggregate) scope.onAggregate(result);
                return result;
            }
        }
        throw SparqlSemanticError("invalid expression", e.loc);
    }
};

bool containsAggregate(const ast::Expression& e) {
    switch (e.exprClass) {
        case ast::ExpressionClass::AGGREGATE: return true;
        case ast::ExpressionClass::TERM: return false;
        case ast::ExpressionClass::CONJUNCTION:
            return std::any_of(static_cast<const ast::ConjunctionExpression&>(e).children.begin(), static_cast<const ast::ConjunctionExpression&>(e).children.end(), [](const auto& c) { return containsAggregate(*c); });
        case ast::ExpressionClass::COMPARISON: {
            const auto& c = static_cast<const ast::ComparisonExpression&>(e);
            return containsAggregate(*c.left) || containsAggregate(*c.right);
        }
        case ast::ExpressionClass::OPERATOR:
            return std::any_of(static_cast<const ast::OperatorExpression&>(e).children.begin(), static_cast<const ast::OperatorExpression&>(e).children.end(), [](const auto& c) { return containsAggregate(*c); });
        case ast::ExpressionClass::FUNCTION:
            return std::any_of(static_cast<const ast::FunctionExpression&>(e).arguments.begin(), static_cast<const ast::FunctionExpression&>(e).arguments.end(), [](const auto& c) { return containsAggregate(*c); });
    }
    return false;
}

//===----------------------------------------------------------------------===//
// Algebra construction + variable binding
//===----------------------------------------------------------------------===//

[[noreturn]] void unsupportedPath(const std::string& what, const location& loc) {
   throw SparqlUnsupportedError("Property path " + what + " is not supported (supported: p+, p*, (p1|p2)+, (^p)+ and their * forms)", loc);
}

class AlgebraBuilder {
    public:
    explicit AlgebraBuilder(SparqlContext& context) : context(context) {}

    NodePtr translateQuery(const ast::QueryNode& query) {
        if (query.queryType == ast::QueryType::DESCRIBE) return translateDescribe(static_cast<const ast::DescribeQuery&>(query));
        return translateSelect(static_cast<const ast::SelectQuery&>(query));
    }

    private:
    SparqlContext& context;
    ExpressionBinder exprs;
    size_t anonymousBlankNodes = 0;

    //a translated group graph pattern whose top-level FILTERs are not applied yet
    struct Group {
        NodePtr node;
        std::vector<std::shared_ptr<ast::Expression>> filters;
    };

    //===------------------------------ patterns ------------------------------===//

    static NodePtr unit() {
        return std::make_shared<UnitNode>();
    }

    Slot slot(const ast::Term& term, VarMap& vars, const std::string& scope) {
        switch (term.termType) {
            case ast::TermType::IRI: return {Slot::Kind::IRI, static_cast<const ast::Iri&>(term).iri};
            case ast::TermType::BLANK_NODE: {
                const auto& bnode = static_cast<const ast::BlankNode&>(term);
                return {Slot::Kind::BLANK_NODE, bnode.anonymous ? "anon" + std::to_string(anonymousBlankNodes++) : bnode.label};
            }
            case ast::TermType::VARIABLE: {
                const auto& name = static_cast<const ast::Variable&>(term).name;
                Slot s{Slot::Kind::VARIABLE, name};
                if (const auto* ref = vars.lookup(name)) {
                s.ref = *ref;
                } else {
                s.isDef = true;
                s.ref = VarRef{scope, name, VarType::BINDING};
                vars.add(name, s.ref);
                }
                return s;
            }
            case ast::TermType::LITERAL: throw SparqlUnsupportedError("literals in triple patterns are not supported", term.loc);
            case ast::TermType::PREFIXED_NAME: break;
        }
        throw SparqlSemanticError("invalid term", term.loc);
    }

    static std::optional<PathStep> pathStep(const ast::PropertyPath& path, bool& swap) {
        swap = false;
        const ast::PropertyPath* p = &path;
        bool inverse = false;
        if (p->pathType == ast::PathType::INVERSE) {
            inverse = true;
            p = p->children.front().get();
        }
        if (p->pathType == ast::PathType::PREDICATE) {
            // ^p swap subject and object
            swap = inverse;
            return std::nullopt;
        }
        if (p->pathType != ast::PathType::ONE_OR_MORE && p->pathType != ast::PathType::ZERO_OR_MORE) {
            if (p->pathType == ast::PathType::SEQUENCE) unsupportedPath("sequence '/'", path.loc);
            if (p->pathType == ast::PathType::ZERO_OR_ONE) unsupportedPath("'?'", path.loc);
            if (p->pathType == ast::PathType::ALTERNATIVE) unsupportedPath("alternative '|' outside of (...)+ / (...)*", path.loc);
            unsupportedPath("nesting", path.loc);
        }
        PathStep step;
        step.minLength = p->pathType == ast::PathType::ZERO_OR_MORE ? 0 : 1;
        const ast::PropertyPath* body = p->children.front().get();
        std::vector<const ast::PropertyPath*> elements;
        if (body->pathType == ast::PathType::ALTERNATIVE) {
            for (const auto& c : body->children) elements.push_back(c.get());
        } else {
            elements.push_back(body);
        }
        std::optional<bool> elementInverse;
        for (const auto* element : elements) {
            bool inv = false;
            if (element->pathType == ast::PathType::INVERSE) {
                inv = true;
                element = element->children.front().get();
            }
            if (element->pathType != ast::PathType::PREDICATE) unsupportedPath("nesting", path.loc);
            if (elementInverse && *elementInverse != inv) unsupportedPath("alternative mixing ^p and p", path.loc);
            elementInverse = inv;
            if (element->predicate->termType != ast::TermType::IRI) unsupportedPath("element that is not an IRI", path.loc);
            const auto& iri = static_cast<const ast::Iri&>(*element->predicate).iri;
            if (std::find(step.iris.begin(), step.iris.end(), iri) == step.iris.end()) step.iris.push_back(iri);
        }
        step.inverse = inverse != *elementInverse;
        return step;
    }

    NodePtr bgp(const std::vector<std::shared_ptr<ast::TriplePattern>>& triples, const std::string& graph) {
        if (graph.empty()) {
            throw SparqlSemanticError("Triple patterns without an explicit GRAPH clause are not supported. Did you forget to define a default graph?", triples.front()->loc);
        }
        auto node = std::make_shared<BgpNode>();
        node->loc = triples.front()->loc;
        node->graphIri = graph;
        node->scope = context.getUniqueScope("bgp");
        for (const auto& t : triples) {
            BoundTriple bound;
            bound.loc = t->loc;
            if (t->path) {
                bool swap = false;
                auto step = pathStep(*t->path, swap);
                const auto* subject = t->subject.get();
                const auto* object = t->object.get();
                if (step) {
                if (subject->termType == ast::TermType::BLANK_NODE || object->termType == ast::TermType::BLANK_NODE) {
                    throw SparqlUnsupportedError("Blank nodes as property path ends are not supported", t->loc);
                }
                // ?x (^p)+ ?y  ==  ?y p+ ?x
                if (step->inverse) std::swap(subject, object);
                bound.subject = slot(*subject, node->vars, node->scope);
                bound.object = slot(*object, node->vars, node->scope);
                step->inverse = false;
                bound.path = step;
                } else {
                // ?x ^p ?y  ==  ?y p ?x
                if (swap) std::swap(subject, object);
                const ast::PropertyPath* p = t->path.get();
                if (p->pathType == ast::PathType::INVERSE) p = p->children.front().get();
                bound.subject = slot(*subject, node->vars, node->scope);
                bound.predicate = slot(*p->predicate, node->vars, node->scope);
                bound.object = slot(*object, node->vars, node->scope);
                }
            } else {
                bound.subject = slot(*t->subject, node->vars, node->scope);
                bound.predicate = slot(*t->predicate, node->vars, node->scope);
                bound.object = slot(*t->object, node->vars, node->scope);
            }
            node->triples.push_back(std::move(bound));
        }
        return node;
    }

    static VarType mergedType(const std::optional<VarRef>& left, const std::optional<VarRef>& right) {
        bool computed = false, nullable = !left || !right;
        for (const auto* ref : {&left, &right}) {
            if (!*ref) continue;
            if ((*ref)->type == VarType::COMPUTED) computed = true;
            if ((*ref)->type == VarType::NULLABLE_BINDING) nullable = true;
            if ((*ref)->type == VarType::VALUE) computed = true;
        }
        if (computed) return VarType::COMPUTED;
        return nullable ? VarType::NULLABLE_BINDING : VarType::BINDING;
    }

    NodePtr binary(AlgebraType type, NodePtr left, NodePtr right) {
        auto node = std::make_shared<BinaryNode>(type, left, right);
        node->loc = right->loc;
        if (type == AlgebraType::MINUS) {
            node->vars = left->vars;
            return node;
        }
        std::string scope;
        for (const auto& [name, leftRef] : left->vars.entries()) {
            if (const auto* rightRef = right->vars.lookup(name)) {
                if (scope.empty()) scope = context.getUniqueScope(type == AlgebraType::JOIN ? "join" : "lj");
                MappingEntry entry{name, VarRef{scope, name}, leftRef, *rightRef};
                entry.out.type = mergedType(entry.left, entry.right);
                node->vars.add(name, entry.out);
                node->mapping.push_back(std::move(entry));
            } else {
                node->vars.add(name, leftRef);
            }
        }
        for (const auto& [name, rightRef] : right->vars.entries()) {
            if (!left->vars.contains(name)) node->vars.add(name, rightRef);
        }
        return node;
    }

    NodePtr join(NodePtr left, NodePtr right) {
        if (left->type == AlgebraType::UNIT) return right;
        if (right->type == AlgebraType::UNIT) return left;
        return binary(AlgebraType::JOIN, std::move(left), std::move(right));
    }

    NodePtr unionOf(NodePtr left, NodePtr right) {
        auto node = std::make_shared<BinaryNode>(AlgebraType::UNION, left, right);
        node->loc = left->loc;
        std::string scope = context.getUniqueScope("union");
        auto addEntry = [&](const std::string& name) {
            MappingEntry entry{name, VarRef{scope, name}};
            if (const auto* ref = left->vars.lookup(name)) entry.left = *ref;
            if (const auto* ref = right->vars.lookup(name)) entry.right = *ref;
            entry.out.type = mergedType(entry.left, entry.right);
            node->vars.add(name, entry.out);
            node->mapping.push_back(std::move(entry));
        };
        for (const auto& [name, ref] : left->vars.entries()) addEntry(name);
        for (const auto& [name, ref] : right->vars.entries()) {
            if (!left->vars.contains(name)) addEntry(name);
        }
        return node;
    }

    NodePtr filter(NodePtr input, const std::vector<std::shared_ptr<ast::Expression>>& constraints) {
        if (constraints.empty()) return input;
        ExprScope scope{&input->vars};
        std::vector<ExprPtr> bound;
        for (const auto& c : constraints) bound.push_back(exprs.bind(*c, scope));
        auto node = std::make_shared<FilterNode>(input, std::move(bound), false);
        node->loc = constraints.front()->loc;
        node->vars = input->vars;
        return node;
    }

    NodePtr finish(Group group) {
        return filter(std::move(group.node), group.filters);
    }

    Group translateGroup(const ast::GroupGraphPattern& group, const std::string& graph) {
        Group result{unit(), {}};
        std::vector<std::shared_ptr<ast::TriplePattern>> triples;
        auto flush = [&]() {
            if (triples.empty()) return;
            result.node = join(result.node, bgp(triples, graph));
            triples.clear();
        };
        for (const auto& element : group.elements) {
            switch (element->patternType) {
                case ast::GraphPatternType::TRIPLES_BLOCK: {
                const auto& block = static_cast<const ast::TriplesBlock&>(*element);
                triples.insert(triples.end(), block.triples.begin(), block.triples.end());
                continue;
                }
                case ast::GraphPatternType::FILTER:
                // FILTERs apply to the whole group, so they do not split the BGP
                result.filters.push_back(static_cast<const ast::FilterPattern&>(*element).constraint);
                continue;
                default:
                break;
            }
            flush();
            switch (element->patternType) {
                case ast::GraphPatternType::GROUP:
                result.node = join(result.node, finish(translateGroup(static_cast<const ast::GroupGraphPattern&>(*element), graph)));
                break;
                case ast::GraphPatternType::OPTIONAL: {
                auto optional = translateGroup(*static_cast<const ast::OptionalGraphPattern&>(*element).pattern, graph);
                auto node = std::static_pointer_cast<BinaryNode>(binary(AlgebraType::LEFT_JOIN, result.node, optional.node));
                node->loc = element->loc;
                if (!optional.filters.empty()) {
                    // LeftJoin(G, A, F): F is evaluated on the merged solution
                    ExprScope scope{&node->vars};
                    std::vector<ExprPtr> conjuncts;
                    for (const auto& f : optional.filters) conjuncts.push_back(exprs.bind(*f, scope));
                    node->expr = conjuncts.size() == 1 ? conjuncts.front() : std::make_shared<ConjunctionExpr>(ExprType::AND, std::move(conjuncts));
                }
                result.node = node;
                break;
                }
                case ast::GraphPatternType::MINUS: {
                auto right = finish(translateGroup(*static_cast<const ast::MinusGraphPattern&>(*element).pattern, graph));
                result.node = binary(AlgebraType::MINUS, result.node, right);
                result.node->loc = element->loc;
                break;
                }
                case ast::GraphPatternType::UNION: {
                const auto& branches = static_cast<const ast::UnionGraphPattern&>(*element).branches;
                NodePtr u = finish(translateGroup(*branches.front(), graph));
                for (size_t i = 1; i < branches.size(); i++) u = unionOf(u, finish(translateGroup(*branches[i], graph)));
                result.node = join(result.node, u);
                break;
                }
                case ast::GraphPatternType::GRAPH: {
                const auto& g = static_cast<const ast::GraphGraphPattern&>(*element);
                if (g.graph->termType != ast::TermType::IRI) throw SparqlUnsupportedError("GRAPH with a variable is not supported", g.graph->loc);
                result.node = join(result.node, finish(translateGroup(*g.pattern, static_cast<const ast::Iri&>(*g.graph).iri)));
                break;
                }
                case ast::GraphPatternType::TRUTH:
                throw SparqlUnsupportedError("TRUTH OF is not yet supported", element->loc);
                case ast::GraphPatternType::BIND: {
                const auto& b = static_cast<const ast::BindPattern&>(*element);
                result.node = extend(result.node, b.variable->name, *b.expression, b.loc);
                break;
                }
                default:
                throw SparqlSemanticError("invalid graph pattern", element->loc);
            }
        }
        flush();
        return result;
    }

    NodePtr extend(NodePtr input, const std::string& var, const ast::Expression& expression, const location& loc) {
        if (input->vars.contains(var)) throw SparqlSemanticError("BIND target ?" + var + " is already in scope in its group graph pattern", loc);
        ExprScope scope{&input->vars};
        auto expr = exprs.bind(expression, scope);
        VarRef out{context.getUniqueScope("bind"), var, VarType::COMPUTED};
        auto node = std::make_shared<ExtendNode>(input, var, out, std::move(expr), false);
        node->loc = loc;
        node->vars = input->vars;
        node->vars.add(var, out);
        return node;
    }

    //===------------------------------ SELECT ------------------------------===//

    NodePtr translateSelect(const ast::SelectQuery& query) {
        NodePtr node = finish(translateGroup(*query.where, context.defaultGraph));
        const auto& modifiers = *query.solutionModifier;

        // SELECT clause
        std::vector<std::string> projection;
        std::vector<std::shared_ptr<ast::ProjectionItem>> selectExprs;
        for (const auto& item : query.projection) {
            const auto& name = item->variable->name;
            if (std::find(projection.begin(), projection.end(), name) != projection.end()) {
                throw SparqlSemanticError("Variable ?" + name + " is projected twice", item->loc);
            }
            projection.push_back(name);
            if (item->expression) selectExprs.push_back(item);
        }

        bool aggregating = !modifiers.groupBy.empty() || !modifiers.having.empty();
        for (const auto& item : selectExprs) aggregating |= containsAggregate(*item->expression);
        for (const auto& h : modifiers.having) aggregating |= containsAggregate(*h);
        for (const auto& o : modifiers.orderBy) aggregating |= containsAggregate(*o->expression);

        std::shared_ptr<GroupNode> group;
        if (aggregating) {
            if (query.selectAll) throw SparqlSemanticError("SELECT * is not allowed together with GROUP BY, HAVING or aggregates", query.loc);
            group = translateGroupBy(node, modifiers);
            node = group;
        }

        ExprScope modifierScope;
        modifierScope.aggregatesAllowed = aggregating;
        modifierScope.aggregateVars = group ? &group->input->vars : nullptr;
        modifierScope.onAggregate = [&](const std::shared_ptr<AggregateExpr>& agg) { registerAggregate(*group, agg); };

        if (aggregating) {
            std::set<std::string> visible;
            for (const auto& [name, ref] : group->vars.entries()) visible.insert(name);
            for (const auto& item : query.projection) {
                const auto& name = item->variable->name;
                if (!item->expression) {
                if (!visible.contains(name)) throw SparqlSemanticError("Variable ?" + name + " is projected but neither grouped (GROUP BY) nor aggregated", item->loc);
                continue;
                }
                if (group->input->vars.contains(name)) throw SparqlSemanticError("SELECT alias ?" + name + " is already bound in WHERE clause", item->loc);
                ExprScope checkScope = modifierScope;
                VarMap visibleVars;
                for (const auto& v : visible) visibleVars.add(v, VarRef{});
                checkScope.vars = &visibleVars;
                checkScope.strictContext = "The SELECT expression for ?" + name;
                exprs.bind(*item->expression, checkScope);
                visible.insert(name);
            }
            for (const auto& item : selectExprs) {
                if (item->expression->exprClass != ast::ExpressionClass::AGGREGATE) continue;
                ExprScope scope = modifierScope;
                scope.vars = &group->vars;
                auto expr = exprs.bind(*item->expression, scope);
                const auto& name = item->variable->name;
                if (group->vars.contains(name)) throw SparqlSemanticError("SELECT alias ?" + name + " is already a GROUP BY key", item->loc);
                group->vars.add(name, aggregateRef(*group, static_cast<const AggregateExpr&>(*expr)));
            }
            if (!modifiers.having.empty()) {
                std::vector<ExprPtr> having;
                for (const auto& h : modifiers.having) {
                ExprScope scope = modifierScope;
                scope.vars = &group->vars;
                auto expr = exprs.bind(*h, scope);
                forEachVariable(*expr, [&](const VariableExpr& v) {
                    if (v.ref) return;
                    for (const auto& item : selectExprs) {
                        if (item->variable->name == v.name) {
                            throw SparqlSemanticError("HAVING references ?" + v.name + ", which is computed by a SELECT expression evaluated after HAVING", h->loc);
                        }
                    }
                });
                having.push_back(std::move(expr));
                }
                auto filterNode = std::make_shared<FilterNode>(node, std::move(having), true);
                filterNode->loc = modifiers.having.front()->loc;
                filterNode->vars = node->vars;
                node = filterNode;
            }
        }

        for (const auto& item : selectExprs) {
            if (aggregating && item->expression->exprClass == ast::ExpressionClass::AGGREGATE) continue;
            const auto& name = item->variable->name;
            if (node->vars.contains(name)) throw SparqlSemanticError("SELECT alias ?" + name + " is already bound", item->loc);
            ExprScope scope = modifierScope;
            scope.vars = &node->vars;
            auto expr = exprs.bind(*item->expression, scope);
            VarRef out{context.getUniqueScope("select"), name + "_0", VarType::VALUE};
            auto extendNode = std::make_shared<ExtendNode>(node, name, out, std::move(expr), true);
            extendNode->loc = item->loc;
            extendNode->vars = node->vars;
            extendNode->vars.add(name, out);
            node = extendNode;
        }

        if (query.selectAll) {
            for (const auto& [name, ref] : node->vars.entries()) projection.push_back(name);
        }
        for (const auto& item : query.projection) {
            const auto& name = item->variable->name;
            if (!node->vars.contains(name)) throw SparqlSemanticError("Selected variable ?" + name + " is not bound in WHERE clause", item->loc);
        }

        if (query.modifier == ast::SelectModifier::DISTINCT) node = distinct(node, projection);
        node = orderBy(node, modifiers, modifierScope);
        node = slice(node, modifiers);
        return project(node, projection, query.loc);
    }

    std::shared_ptr<GroupNode> translateGroupBy(const NodePtr& input, const ast::SolutionModifier& modifiers) {
        auto group = std::make_shared<GroupNode>(input);
        group->loc = input->loc;
        group->scope = context.getUniqueScope("aggr");
        size_t hiddenKeys = 0;
        auto isKey = [&](const std::string& name) {
            return std::any_of(group->keys.begin(), group->keys.end(), [&](const GroupKey& k) { return k.name == name; });
        };
        for (const auto& condition : modifiers.groupBy) {
            const auto& e = *condition->expression;
            bool plainVariable = !condition->alias && e.exprClass == ast::ExpressionClass::TERM &&
                static_cast<const ast::TermExpression&>(e).term->termType == ast::TermType::VARIABLE;
            if (plainVariable) {
                const auto& name = static_cast<const ast::Variable&>(*static_cast<const ast::TermExpression&>(e).term).name;
                if (isKey(name)) continue;
                const auto* ref = input->vars.lookup(name);
                if (!ref) throw SparqlSemanticError("GROUP BY variable ?" + name + " is not bound in WHERE clause", condition->loc);
                group->keys.push_back(GroupKey{name, nullptr, *ref});
                continue;
            }
            GroupKey key;
            if (condition->alias) {
                key.name = condition->alias->name;
                if (input->vars.contains(key.name)) throw SparqlSemanticError("GROUP BY alias ?" + key.name + " is already bound in WHERE clause", condition->loc);
                if (isKey(key.name)) throw SparqlSemanticError("GROUP BY alias ?" + key.name + " is defined twice", condition->loc);
            } else {
                key.name = "__gk" + std::to_string(hiddenKeys++);
            }
            key.expr = exprs.bind(e, ExprScope{&input->vars, false, nullptr, nullptr, "GROUP BY expression"});
            key.out = VarRef{group->scope, "key" + std::to_string(group->keys.size()), VarType::COMPUTED};
            group->keys.push_back(std::move(key));
        }
        for (const auto& key : group->keys) group->vars.add(key.name, key.out);
        return group;
    }

    static VarType aggregateType(AggFn fn) {
        switch (fn) {
            case AggFn::MIN:
            case AggFn::MAX:
            case AggFn::SAMPLE:
                return VarType::COMPUTED;
            default:
                return VarType::VALUE;
        }
    }
    static bool aggregateHasPostMap(AggFn fn) {
        return fn == AggFn::COUNT || fn == AggFn::AVG || fn == AggFn::GROUP_CONCAT;
    }

    void registerAggregate(GroupNode& group, const std::shared_ptr<AggregateExpr>& agg) {
        auto key = agg->key();
        for (const auto& existing : group.aggregates) {
            if (existing->key() == key) return;
        }
        size_t i = group.aggregates.size();
        group.aggregates.push_back(agg);
        group.aggregateRefs.push_back(VarRef{group.scope, "agg" + std::to_string(i) + (aggregateHasPostMap(agg->fn) ? "_term" : ""), aggregateType(agg->fn)});
    }

    static VarRef aggregateRef(const GroupNode& group, const AggregateExpr& agg) {
        auto key = agg.key();
        for (size_t i = 0; i < group.aggregates.size(); i++) {
            if (group.aggregates[i]->key() == key) return group.aggregateRefs[i];
        }
        throw SparqlSemanticError("aggregate is not registered", agg.loc);
    }

    NodePtr distinct(NodePtr input, const std::vector<std::string>& projection) {
        auto node = std::make_shared<DistinctNode>(input, projection);
        node->loc = input->loc;
        for (const auto& name : projection) node->vars.add(name, *input->vars.lookup(name));
        return node;
    }

    NodePtr orderBy(NodePtr input, const ast::SolutionModifier& modifiers, const ExprScope& modifierScope) {
        if (modifiers.orderBy.empty()) return input;
        auto node = std::make_shared<OrderByNode>(input);
        node->loc = modifiers.orderBy.front()->loc;
        for (const auto& condition : modifiers.orderBy) {
            ExprScope scope = modifierScope;
            scope.vars = &input->vars;
            scope.strictContext = "ORDER BY";
            node->keys.push_back(OrderKey{exprs.bind(*condition->expression, scope), condition->orderType == ast::OrderType::DESCENDING});
        }
        node->vars = input->vars;
        return node;
    }

    static NodePtr slice(NodePtr input, const ast::SolutionModifier& modifiers) {
        if (!modifiers.limit && !modifiers.offset) return input;
        auto node = std::make_shared<SliceNode>(input);
        node->loc = modifiers.loc;
        node->offset = modifiers.offset;
        node->limit = modifiers.limit;
        node->vars = input->vars;
        return node;
    }

    static NodePtr project(NodePtr input, std::vector<std::string> projection, const location& loc) {
        auto node = std::make_shared<ProjectNode>(input, std::move(projection));
        node->loc = loc;
        for (const auto& name : node->projection) node->vars.add(name, *input->vars.lookup(name));
        return node;
    }

    //===------------------------------ DESCRIBE ------------------------------===//

    static bool certainlyBound(const ast::GroupGraphPattern& group, const std::string& name) {
        for (const auto& element : group.elements) {
            switch (element->patternType) {
                case ast::GraphPatternType::TRIPLES_BLOCK:
                for (const auto& t : static_cast<const ast::TriplesBlock&>(*element).triples) {
                    for (const auto* term : {t->subject.get(), t->predicate.get(), t->object.get()}) {
                        if (term && term->termType == ast::TermType::VARIABLE && static_cast<const ast::Variable&>(*term).name == name) return true;
                    }
                }
                break;
                case ast::GraphPatternType::GROUP:
                if (certainlyBound(static_cast<const ast::GroupGraphPattern&>(*element), name)) return true;
                break;
                case ast::GraphPatternType::GRAPH:
                if (certainlyBound(*static_cast<const ast::GraphGraphPattern&>(*element).pattern, name)) return true;
                break;
                default:
                break;
            }
        }
        return false;
    }

    // DESCRIBE, restricted to rule 1 of the Concise Bounded Description (all triples with the resource as subject)
    NodePtr translateDescribe(const ast::DescribeQuery& query) {
        const auto& modifiers = *query.solutionModifier;
        if (!modifiers.groupBy.empty() || !modifiers.having.empty() || !modifiers.orderBy.empty() || modifiers.limit || modifiers.offset) {
            throw SparqlUnsupportedError("solution modifiers are not yet supported on DESCRIBE queries", modifiers.loc);
        }
        if (context.defaultGraph.empty()) throw SparqlSemanticError("DESCRIBE reads descriptions from the default graph, but no default graph is defined", query.loc);
        if (query.describeAll && !query.where) throw SparqlSemanticError("DESCRIBE * requires a WHERE clause", query.loc);

        // in-scope variables of the WHERE clause
        VarMap inScope;
        if (query.where) inScope = finish(translateGroup(*query.where, context.defaultGraph))->vars;

        std::vector<std::shared_ptr<ast::Term>> targets;
        auto addTarget = [&](const std::shared_ptr<ast::Term>& t) {
            auto same = [&](const std::shared_ptr<ast::Term>& o) {
                if (o->termType != t->termType) return false;
                if (t->termType == ast::TermType::VARIABLE) return static_cast<const ast::Variable&>(*o).name == static_cast<const ast::Variable&>(*t).name;
                return static_cast<const ast::Iri&>(*o).iri == static_cast<const ast::Iri&>(*t).iri;
            };
            if (std::none_of(targets.begin(), targets.end(), same)) targets.push_back(t);
        };
        if (query.describeAll) {
            for (const auto& [name, ref] : inScope.entries()) {
                auto v = std::make_shared<ast::Variable>(name);
                v->loc = query.loc;
                addTarget(v);
            }
            if (targets.empty()) throw SparqlSemanticError("DESCRIBE * : the WHERE clause binds no variables", query.loc);
        } else {
            for (const auto& t : query.targets) addTarget(t);
        }
        for (const auto& t : targets) {
            if (t->termType == ast::TermType::VARIABLE && !inScope.contains(static_cast<const ast::Variable&>(*t).name)) {
                throw SparqlSemanticError("Described variable ?" + static_cast<const ast::Variable&>(*t).name + " is not bound in WHERE clause", t->loc);
            }
        }

        const std::string subjectVar = context.getFreshVariable("subject");
        const std::string predicateVar = context.getFreshVariable("predicate");
        const std::string objectVar = context.getFreshVariable("object");

        NodePtr result;
        for (const auto& t : targets) {
            auto describe = [&]() {
                auto predicate = std::make_shared<ast::Variable>(predicateVar);
                auto object = std::make_shared<ast::Variable>(objectVar);
                predicate->loc = object->loc = t->loc;
                auto triple = std::make_shared<ast::TriplePattern>(t, predicate, nullptr, object);
                triple->loc = t->loc;
                return bgp({triple}, context.defaultGraph);
            };

            std::shared_ptr<ast::Expression> subject;
            NodePtr branch;
            if (t->termType == ast::TermType::VARIABLE) {
                const auto& name = static_cast<const ast::Variable&>(*t).name;
                Group where = translateGroup(*query.where, context.defaultGraph);
                if (!certainlyBound(*query.where, name)) {
                auto var = std::make_shared<ast::TermExpression>(t);
                var->loc = t->loc;
                auto boundCall = std::make_shared<ast::FunctionExpression>("BOUND", nullptr, std::vector<std::shared_ptr<ast::Expression>>{var});
                boundCall->loc = t->loc;
                where.filters.push_back(boundCall);
                }
                NodePtr whereNode = finish(std::move(where));
                branch = join(whereNode, describe());
                subject = std::make_shared<ast::TermExpression>(t);
            } else {
                branch = describe();
                subject = std::make_shared<ast::TermExpression>(t);
            }
            subject->loc = t->loc;
            branch = extend(branch, subjectVar, *subject, query.loc);
            result = result ? unionOf(result, branch) : branch;
        }

        std::vector<std::string> projection{subjectVar, predicateVar, objectVar};
        return project(distinct(result, projection), projection, query.loc);
    }
};

} // namespace

std::shared_ptr<algebra::Node> SparqlAnalyzer::analyze(const std::shared_ptr<ast::QueryNode>& query) {
   Canonicalizer(context).run(*query);
   return AlgebraBuilder(context).translateQuery(*query);
}

} // namespace gengodb::sparql
