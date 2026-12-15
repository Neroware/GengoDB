#include "gengodb/compiler/frontend/sparql/sparql_analyzer.h"

#include "gengodb/compiler/frontend/sparql/frontend_error.h"

#include <algorithm>
#include <cassert>
#include <cctype>
#include <functional>

namespace gengodb::sparql {

// short catalog alias of a graph IRI (file://.../coffee.ttl#rdf -> coffee), as used by the catalog.
std::string uriAlias(const std::string& uri) {
    std::string name = uri;
    if (auto hash = name.rfind('#'); hash != std::string::npos) name = name.substr(0, hash);
    if (auto slash = name.rfind('/'); slash != std::string::npos) name = name.substr(slash + 1);
    if (auto dot = name.rfind('.'); dot != std::string::npos) name = name.substr(0, dot);
    if (name.empty()) name = "graph";
    std::string result;
    for (char c : name) result += (std::isalnum(static_cast<unsigned char>(c)) || c == '_') ? c : '_';
    if (std::isdigit(static_cast<unsigned char>(result[0]))) result = "g_" + result;
    return result;
}

namespace {

template <class T>
const T& as(const ast::GraphPattern& pattern) {
    assert(pattern.patternType == T::cType);
    return static_cast<const T&>(pattern);
}
void forEachVariable(const ast::Expression& expression, const std::function<void(const std::string&)>& fn) {
    switch (expression.exprClass) {
        case ast::ExpressionClass::TERM: {
            const auto& term = *static_cast<const ast::TermExpression&>(expression).term;
            if (term.termType == ast::TermType::VARIABLE) fn(static_cast<const ast::Variable&>(term).name);
            return;
        }
        case ast::ExpressionClass::CONJUNCTION:
            for (const auto& child : static_cast<const ast::ConjunctionExpression&>(expression).children) forEachVariable(*child, fn);
            return;
        case ast::ExpressionClass::COMPARISON: {
            const auto& comparison = static_cast<const ast::ComparisonExpression&>(expression);
            forEachVariable(*comparison.left, fn);
            forEachVariable(*comparison.right, fn);
            return;
        }
        case ast::ExpressionClass::OPERATOR:
            for (const auto& child : static_cast<const ast::OperatorExpression&>(expression).children) forEachVariable(*child, fn);
            return;
        case ast::ExpressionClass::FUNCTION:
            for (const auto& argument : static_cast<const ast::FunctionExpression&>(expression).arguments) forEachVariable(*argument, fn);
            return;
        case ast::ExpressionClass::AGGREGATE: {
            const auto& aggregate = static_cast<const ast::AggregateExpression&>(expression);
            if (aggregate.argument) forEachVariable(*aggregate.argument, fn);
            return;
        }
    }
}
const ast::Variable* variableOf(const ast::Expression& expression) {
    if (expression.exprClass != ast::ExpressionClass::TERM) return nullptr;
    const auto& term = static_cast<const ast::TermExpression&>(expression).term;
    return term->termType == ast::TermType::VARIABLE ? static_cast<const ast::Variable*>(term.get()) : nullptr;
}

} // namespace

SparqlAnalyzer::SparqlAnalyzer(std::string defaultGraph) : defaultGraph(std::move(defaultGraph)) {}

//===----------------------------------------------------------------------===//
// Query
//===----------------------------------------------------------------------===//

std::shared_ptr<ast::BoundQuery> SparqlAnalyzer::analyze(const ast::QueryNode& query) {
    assert(query.queryType == ast::QueryType::SELECT && query.where && "analyze expects a canonical SELECT query");
    const auto& select = static_cast<const ast::SelectQuery&>(query);
    for (const auto& clause : query.datasetClauses) {
        if (!clause->named) defaultGraph = static_cast<const ast::Iri&>(*clause->iri).iri;
    }

    auto result = std::make_shared<ast::BoundQuery>();
    result->loc = query.loc;
    variableScope = context.getUniqueScope("vars");
    result->where = analyzeGroup(*query.where, ast::GroupKind::BASIC, query.where->loc, {});
    if (graphs.empty()) registerGraph(defaultGraph);
    result->graphs = graphs;

    if (select.selectAll) {
        for (auto& variable : context.definedVariables()) result->projection.push_back({variable->name, variable});
    } else {
        for (const auto& item : select.projection) {
            result->projection.push_back({item->variable->name, boundVariable(item->variable->name, item->loc, "selected")});
        }
    }
    result->distinct = select.modifier == ast::SelectModifier::DISTINCT;
    analyzeSolutionModifiers(select, *result);
    return result;
}

std::shared_ptr<VariableReference> SparqlAnalyzer::boundVariable(const std::string& name, const location& loc, const std::string& clause) {
   auto variable = context.lookup(name);
   if (!variable) throw SparqlSemanticError(clause + " variable ?" + name + " is not bound in the WHERE clause", loc);
   return variable;
}

void SparqlAnalyzer::analyzeSolutionModifiers(const ast::SelectQuery& select, ast::BoundQuery& result) {
    const auto& modifier = select.solutionModifier;
    if (!modifier) return;
    result.limit = modifier->limit;
    result.offset = modifier->offset;
    std::string keyScope;
    for (size_t i = 0; i < modifier->orderBy.size(); i++) {
        const auto& condition = *modifier->orderBy[i];
        ast::BoundOrderKey key;
        key.loc = condition.loc;
        key.descending = condition.orderType == ast::OrderType::DESCENDING;
        if (const auto* variable = variableOf(*condition.expression)) {
            key.column = boundVariable(variable->name, condition.loc, "ORDER BY");
        } else {
            if (keyScope.empty()) keyScope = context.getUniqueScope("orderby");
            key.column = std::make_shared<VariableReference>(keyScope, "key" + std::to_string(i), VariableKind::VALUE, false);
            key.expression = condition.expression;
            key.resolution = resolve(*condition.expression, {}, true);
        }
        result.orderBy.push_back(std::move(key));
    }
}

//===----------------------------------------------------------------------===//
// Graph sources
//===----------------------------------------------------------------------===//

std::shared_ptr<ast::GraphReference> SparqlAnalyzer::registerGraph(const std::string& iri) {
    if (auto it = graphsByIri.find(iri); it != graphsByIri.end()) 
        return it->second;
    std::string alias = uriAlias(iri);
    for (const auto& graph : graphs) {
        if (graph->alias == alias) {
            alias += "_" + std::to_string(graphs.size());
            break;
        }
    }
    auto graph = std::make_shared<ast::GraphReference>(ast::GraphReference{iri, alias});
    graphsByIri[iri] = graph;
    graphs.push_back(graph);
    return graph;
}

std::shared_ptr<ast::GraphReference> SparqlAnalyzer::graphOf(const ast::TriplePattern& triple) {
   return registerGraph(triple.graph ? static_cast<const ast::Iri&>(*triple.graph).iri : defaultGraph);
}

//===----------------------------------------------------------------------===//
// Group graph patterns
//===----------------------------------------------------------------------===//

std::shared_ptr<ast::BoundGroup> SparqlAnalyzer::analyzeGroup(const ast::GroupGraphPattern& group, ast::GroupKind kind, const location& loc, std::set<std::string> outer) {
    auto result = std::make_shared<ast::BoundGroup>(loc, kind);
    groups.push_back(GroupState{{}, {}, std::move(outer)});
    auto addVarsToGroup = [this](const std::set<std::string>& bound, const std::set<std::string>* certain) {
        auto& state = groups.back();
        state.bound.insert(bound.begin(), bound.end());
        if (certain) state.certain.insert(certain->begin(), certain->end());
    };
    for (const auto& element : group.elements) {
        switch (element->patternType) {
            case ast::GraphPatternType::TRIPLES_BLOCK:
                for (const auto& triple : as<ast::TriplesBlock>(*element).triples) analyzeTriple(*triple, *result);
                break;
            case ast::GraphPatternType::GROUP: {
                auto sub = analyzeGroup(as<ast::GroupGraphPattern>(*element), ast::GroupKind::BASIC, element->loc, {});
                std::set<std::string> bound;
                for (const auto& [name, variable] : sub->produced) bound.insert(name);
                addVarsToGroup(bound, &sub->certain);
                result->elements.push_back(std::move(sub));
                break;
            }
            case ast::GraphPatternType::OPTIONAL: {
                auto sub = analyzeGroup(*as<ast::OptionalGraphPattern>(*element).pattern, ast::GroupKind::OPTIONAL, element->loc, groups.back().bound);
                std::set<std::string> bound;
                for (const auto& [name, variable] : sub->produced) bound.insert(name);
                addVarsToGroup(bound, nullptr);
                result->elements.push_back(std::move(sub));
                break;
            }
            case ast::GraphPatternType::UNION:
                result->elements.push_back(analyzeUnion(as<ast::UnionGraphPattern>(*element)));
                break;
            case ast::GraphPatternType::BIND:
                result->elements.push_back(analyzeBind(as<ast::BindPattern>(*element)));
                break;
            case ast::GraphPatternType::FILTER:
                result->elements.push_back(analyzeFilter(as<ast::FilterPattern>(*element)));
                break;
            case ast::GraphPatternType::GRAPH:
                assert(false && "GRAPH is removed by the canonicalizer");
                break;
        }
    }

    GroupState state = std::move(groups.back());
    groups.pop_back();
    for (const auto& name : state.bound) result->produced[name] = context.lookup(name);
    result->certain = std::move(state.certain);
    result->visible = result->produced;
    for (const auto& name : state.outer) {
        if (auto variable = context.lookup(name)) result->visible.emplace(name, std::move(variable));
    }
    return result;
}

void SparqlAnalyzer::analyzeTriple(const ast::TriplePattern& triple, ast::BoundGroup& group) {
    if (triple.path) {
        auto path = std::make_shared<ast::BoundPath>(triple.loc);
        path->graph = graphOf(triple);
        path->subject = bindTerm(*triple.subject);
        path->object = bindTerm(*triple.object);
        path->minLength = triple.path->pathType == ast::PathType::ONE_OR_MORE ? 1 : 0;
        const auto& body = *triple.path->children.front();
        if (body.pathType == ast::PathType::ALTERNATIVE) {
            for (const auto& step : body.children) path->predicates.push_back(static_cast<const ast::Iri&>(*step->predicate).iri);
        } else {
            path->predicates.push_back(static_cast<const ast::Iri&>(*body.predicate).iri);
        }
        group.elements.push_back(std::move(path));
        return;
    }
    auto bound = std::make_shared<ast::BoundTriple>(triple.loc);
    bound->graph = graphOf(triple);
    bound->subject = bindTerm(*triple.subject);
    bound->predicate = bindTerm(*triple.predicate);
    bound->object = bindTerm(*triple.object);
    group.elements.push_back(std::move(bound));
}

ast::BoundTerm SparqlAnalyzer::bindTerm(const ast::Term& term) {
    ast::BoundTerm result;
    switch (term.termType) {
        case ast::TermType::VARIABLE: {
            const auto& name = static_cast<const ast::Variable&>(term).name;
            auto& state = groups.back();
            state.bound.insert(name);
            state.certain.insert(name);
            result.kind = ast::BoundTerm::Kind::VARIABLE;
            result.variable = context.lookup(name);
            if (!result.variable) {
                result.variable = std::make_shared<VariableReference>(variableScope, name, VariableKind::BINDING, false);
                result.isDefinition = true;
                context.define(result.variable);
            }
            return result;
        }
        case ast::TermType::IRI:
            result.kind = ast::BoundTerm::Kind::IRI;
            result.value = static_cast<const ast::Iri&>(term).iri;
            return result;
        case ast::TermType::BLANK_NODE:
            result.kind = ast::BoundTerm::Kind::BLANK_NODE;
            result.value = static_cast<const ast::BlankNode&>(term).label;
            return result;
        case ast::TermType::PREFIXED_NAME:
        case ast::TermType::LITERAL:
            break;
    }
    throw SparqlUnsupportedError("unexpected term in a canonical triple pattern", term.loc);
}

//===----------------------------------------------------------------------===//
// UNION
//===----------------------------------------------------------------------===//

std::shared_ptr<ast::BoundUnion> SparqlAnalyzer::analyzeUnion(const ast::UnionGraphPattern& unionPattern) {
    auto result = std::make_shared<ast::BoundUnion>(unionPattern.loc);
    std::vector<SparqlContext::ResolverScope> branchScopes;
    std::set<std::string> certain;
    std::string savedScope = variableScope;
    for (const auto& branch : unionPattern.branches) {
        context.pushResolverScope();
        variableScope = context.getUniqueScope("vars");
        auto bound = analyzeGroup(*branch, ast::GroupKind::BASIC, branch->loc, {});
        branchScopes.push_back(context.popResolverScope());
        if (result->branches.empty()) {
            certain = bound->certain;
        } else {
            std::erase_if(certain, [&](const std::string& name) { return !bound->certain.count(name); });
        }
        auto& state = groups.back();
        for (const auto& [name, variable] : bound->produced) state.bound.insert(name);
        result->branches.push_back(std::move(bound));
    }
    variableScope = savedScope;
    groups.back().certain.insert(certain.begin(), certain.end());

    SparqlContext::ResolverScope merged = std::move(branchScopes.front());
    for (size_t i = 1; i < branchScopes.size(); i++) {
        const auto& right = branchScopes[i];
        std::vector<std::string> names = merged.order;
        for (const auto& name : right.order) {
            if (std::find(names.begin(), names.end(), name) == names.end()) names.push_back(name);
        }
        auto scope = context.getUniqueScope("union");
        ast::UnionMerge merge;
        SparqlContext::ResolverScope next;
        for (const auto& name : names) {
            auto find = [&](const SparqlContext::ResolverScope& side) -> std::shared_ptr<VariableReference> {
                auto it = side.variables.find(name);
                return it == side.variables.end() ? nullptr : it->second;
            };
            auto left = find(merged);
            auto rightColumn = find(right);
            VariableKind kind = (left ? left : rightColumn)->kind;
            bool nullable = !left || !rightColumn;
            for (const auto& column : {left, rightColumn}) {
                if (column && column->nullable) {
                nullable = true;
                kind = column->kind;
                }
            }
            auto column = std::make_shared<VariableReference>(scope, name, kind, nullable);
            merge.columns.push_back({column, left, rightColumn});
            next.variables[name] = column;
            next.order.push_back(name);
        }
        result->merges.push_back(std::move(merge));
        merged = std::move(next);
    }
    for (const auto& name : merged.order) context.define(merged.variables.at(name));
    return result;
}

//===----------------------------------------------------------------------===//
// FILTER and BIND
//===----------------------------------------------------------------------===//

VariableMapping SparqlAnalyzer::resolve(const ast::Expression& expression, const std::set<std::string>& visible, bool all) {
    VariableMapping result;
    forEachVariable(expression, [&](const std::string& name) {
        if (!all && !visible.count(name)) return;
        if (auto variable = context.lookup(name)) result[name] = std::move(variable);
    });
    return result;
}

std::shared_ptr<ast::BoundFilter> SparqlAnalyzer::analyzeFilter(const ast::FilterPattern& filter) {
    const auto& state = groups.back();
    std::set<std::string> visible = state.bound;
    visible.insert(state.outer.begin(), state.outer.end());
    auto result = std::make_shared<ast::BoundFilter>(filter.loc, filter.constraint);
    result->resolution = resolve(*filter.constraint, visible, false);
    return result;
}

std::shared_ptr<ast::BoundExtend> SparqlAnalyzer::analyzeBind(const ast::BindPattern& bind) {
    const auto& name = bind.variable->name;
    auto& state = groups.back();
    if (state.bound.count(name)) 
        throw SparqlSemanticError("BIND target ?" + name + " is already in scope in its group graph pattern", bind.variable->loc);
    if (context.lookup(name)) 
        throw SparqlUnsupportedError("BIND target ?" + name + " is also bound outside of its group graph pattern (not supported yet)", bind.variable->loc);
    auto result = std::make_shared<ast::BoundExtend>(bind.loc, bind.expression);
    result->resolution = resolve(*bind.expression, state.bound, false);
    result->target = std::make_shared<VariableReference>(context.getUniqueScope("bind"), name, VariableKind::VALUE, true);
    context.define(result->target);
    state.bound.insert(name);
    return result;
}

} // namespace gengodb::sparql
