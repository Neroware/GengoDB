#include "gengodb/compiler/frontend/sparql/sparql_analyzer.h"

#include "gengodb/compiler/frontend/sparql/frontend_error.h"
#include "gengodb/runtime/GraphData.h"

#include <algorithm>
#include <cassert>
#include <cctype>
#include <charconv>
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

bool containsAggregate(const ast::Expression& expression) {
    auto any = [](const std::vector<std::shared_ptr<ast::Expression>>& children) {
        return std::any_of(children.begin(), children.end(), [](const auto& child) { return containsAggregate(*child); });
    };
    switch (expression.exprClass) {
        case ast::ExpressionClass::TERM:
            return false;
        case ast::ExpressionClass::CONJUNCTION:
            return any(static_cast<const ast::ConjunctionExpression&>(expression).children);
        case ast::ExpressionClass::COMPARISON: {
            const auto& comparison = static_cast<const ast::ComparisonExpression&>(expression);
            return containsAggregate(*comparison.left) || containsAggregate(*comparison.right);
        }
        case ast::ExpressionClass::OPERATOR:
            return any(static_cast<const ast::OperatorExpression&>(expression).children);
        case ast::ExpressionClass::FUNCTION:
            return any(static_cast<const ast::FunctionExpression&>(expression).arguments);
        case ast::ExpressionClass::AGGREGATE:
            return true;
    }
    return false;
}

void rejectAggregates(const ast::Expression& expression, const std::string& clause) {
    if (containsAggregate(expression)) throw SparqlSemanticError("aggregates are not allowed in " + clause + " (only in SELECT, HAVING and ORDER BY)", expression.loc);
}

using Replacement = std::function<std::shared_ptr<ast::Expression>(const std::shared_ptr<ast::Expression>&)>;
std::shared_ptr<ast::Expression> rewrite(const std::shared_ptr<ast::Expression>& expression, const Replacement& replace) {
    if (auto replaced = replace(expression)) return replaced;
    bool changed = false;
    auto children = [&](const std::vector<std::shared_ptr<ast::Expression>>& expressions) {
        std::vector<std::shared_ptr<ast::Expression>> result;
        for (const auto& child : expressions) {
            result.push_back(rewrite(child, replace));
            changed |= result.back() != child;
        }
        return result;
    };
    std::shared_ptr<ast::Expression> result;
    switch (expression->exprClass) {
        case ast::ExpressionClass::TERM:
            return expression;
        case ast::ExpressionClass::CONJUNCTION:
            result = std::make_shared<ast::ConjunctionExpression>(expression->type, children(static_cast<const ast::ConjunctionExpression&>(*expression).children));
            break;
        case ast::ExpressionClass::COMPARISON: {
            const auto& comparison = static_cast<const ast::ComparisonExpression&>(*expression);
            auto operands = children({comparison.left, comparison.right});
            result = std::make_shared<ast::ComparisonExpression>(expression->type, operands[0], operands[1]);
            break;
        }
        case ast::ExpressionClass::OPERATOR:
            result = std::make_shared<ast::OperatorExpression>(expression->type, children(static_cast<const ast::OperatorExpression&>(*expression).children));
            break;
        case ast::ExpressionClass::FUNCTION: {
            const auto& call = static_cast<const ast::FunctionExpression&>(*expression);
            result = std::make_shared<ast::FunctionExpression>(call.builtinName, call.iri, children(call.arguments));
            break;
        }
        case ast::ExpressionClass::AGGREGATE: {
            const auto& aggregate = static_cast<const ast::AggregateExpression&>(*expression);
            if (!aggregate.argument) return expression;
            auto copy = std::make_shared<ast::AggregateExpression>(aggregate.aggregateType, aggregate.distinct, children({aggregate.argument}).front());
            copy->separator = aggregate.separator;
            result = std::move(copy);
            break;
        }
    }
    if (!changed) return expression;
    result->loc = expression->loc;
    return result;
}

bool sameTerm(const ast::Term& left, const ast::Term& right) {
    if (left.termType != right.termType) return false;
    switch (left.termType) {
        case ast::TermType::VARIABLE:
            return static_cast<const ast::Variable&>(left).name == static_cast<const ast::Variable&>(right).name;
        case ast::TermType::IRI:
            return static_cast<const ast::Iri&>(left).iri == static_cast<const ast::Iri&>(right).iri;
        case ast::TermType::PREFIXED_NAME: {
            const auto& l = static_cast<const ast::PrefixedName&>(left);
            const auto& r = static_cast<const ast::PrefixedName&>(right);
            return l.prefix == r.prefix && l.local == r.local;
        }
        case ast::TermType::BLANK_NODE:
            return static_cast<const ast::BlankNode&>(left).label == static_cast<const ast::BlankNode&>(right).label;
        case ast::TermType::LITERAL: {
            const auto& l = static_cast<const ast::Literal&>(left);
            const auto& r = static_cast<const ast::Literal&>(right);
            if (l.literalType != r.literalType || l.lexicalForm != r.lexicalForm || l.langTag != r.langTag || !l.datatype != !r.datatype) return false;
            return !l.datatype || sameTerm(*l.datatype, *r.datatype);
        }
    }
    return false;
}

bool sameExpression(const ast::Expression& left, const ast::Expression& right) {
    if (left.exprClass != right.exprClass || left.type != right.type) return false;
    auto sameList = [](const std::vector<std::shared_ptr<ast::Expression>>& l, const std::vector<std::shared_ptr<ast::Expression>>& r) {
        return std::equal(l.begin(), l.end(), r.begin(), r.end(), [](const auto& a, const auto& b) { return sameExpression(*a, *b); });
    };
    switch (left.exprClass) {
        case ast::ExpressionClass::TERM:
            return sameTerm(*static_cast<const ast::TermExpression&>(left).term, *static_cast<const ast::TermExpression&>(right).term);
        case ast::ExpressionClass::CONJUNCTION:
            return sameList(static_cast<const ast::ConjunctionExpression&>(left).children, static_cast<const ast::ConjunctionExpression&>(right).children);
        case ast::ExpressionClass::COMPARISON: {
            const auto& l = static_cast<const ast::ComparisonExpression&>(left);
            const auto& r = static_cast<const ast::ComparisonExpression&>(right);
            return sameExpression(*l.left, *r.left) && sameExpression(*l.right, *r.right);
        }
        case ast::ExpressionClass::OPERATOR:
            return sameList(static_cast<const ast::OperatorExpression&>(left).children, static_cast<const ast::OperatorExpression&>(right).children);
        case ast::ExpressionClass::FUNCTION: {
            const auto& l = static_cast<const ast::FunctionExpression&>(left);
            const auto& r = static_cast<const ast::FunctionExpression&>(right);
            if (l.builtinName != r.builtinName || !l.iri != !r.iri || (l.iri && !sameTerm(*l.iri, *r.iri))) return false;
            return sameList(l.arguments, r.arguments);
        }
        case ast::ExpressionClass::AGGREGATE: {
            const auto& l = static_cast<const ast::AggregateExpression&>(left);
            const auto& r = static_cast<const ast::AggregateExpression&>(right);
            if (l.aggregateType != r.aggregateType || l.distinct != r.distinct || l.separator != r.separator || !l.argument != !r.argument) return false;
            return !l.argument || sameExpression(*l.argument, *r.argument);
        }
    }
    return false;
}

float parseThreshold(const ast::Literal& literal) {
    const auto& text = literal.lexicalForm;
    float value = 0.0f;
    auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (error != std::errc() || end != text.data() + text.size() || !(value >= 0.0f && value <= 1.0f))
        throw SparqlSemanticError("TRUTH OF threshold must be in [0, 1], got " + text, literal.loc);
    return value;
}

std::shared_ptr<ast::Expression> variableExpression(const std::string& name, const location& loc) {
    auto variable = std::make_shared<ast::Variable>(name);
    variable->loc = loc;
    auto result = std::make_shared<ast::TermExpression>(std::move(variable));
    result->loc = loc;
    return result;
}

} // namespace

SparqlAnalyzer::SparqlAnalyzer(DatasetEnvironment environment) : environment(std::move(environment)) {}

//===----------------------------------------------------------------------===//
// Query
//===----------------------------------------------------------------------===//

std::shared_ptr<ast::BoundQuery> SparqlAnalyzer::analyze(const ast::QueryNode& query) {
    const auto& loaded = environment.loadedGraphs;
    defaultGraph = lingodb::runtime::kEmptyRdfGraph;
    if (query.datasetClauses.empty() && (!loaded || loaded->contains(environment.defaultGraph))) defaultGraph = environment.defaultGraph;
    bool hasFrom = false;
    for (const auto& clause : query.datasetClauses) {
        const auto& iri = static_cast<const ast::Iri&>(*clause->iri).iri;
        if (loaded && !loaded->contains(iri)) throw SparqlSemanticError("graph <" + iri + "> is not loaded", clause->loc);
        if (clause->named) {
            if (loaded && !environment.visibleGraphs.contains(iri)) throw SparqlSemanticError("graph <" + iri + "> is not part of any dataset", clause->loc);
            continue;
        }
        if (hasFrom) throw SparqlUnsupportedError("merging several default graphs is not supported", clause->loc);
        hasFrom = true;
        defaultGraph = iri;
    }

    auto result = std::make_shared<ast::BoundQuery>();
    result->loc = query.loc;
    variableScope = context.getUniqueScope("vars");
    if (query.where) result->where = analyzeGroup(*query.where, ast::GroupKind::BASIC, query.where->loc, {});
    switch (query.queryType) {
        case ast::QueryType::SELECT: {
            const auto& select = static_cast<const ast::SelectQuery&>(query);
            assert(select.where && "analyze expects a canonical query");
            if (graphs.empty()) registerGraph(defaultGraph);
            result->graphs = graphs;
            result->distinct = select.modifier == ast::SelectModifier::DISTINCT;
            analyzeSolutionModifiers(select, {"SELECT", select.selectAll, select.projection}, *result);
            break;
        }
        case ast::QueryType::DESCRIBE:
            analyzeDescribe(static_cast<const ast::DescribeQuery&>(query), *result);
            break;
        case ast::QueryType::ASK:
            analyzeAsk(static_cast<const ast::AskQuery&>(query), *result);
            break;
    }
    return result;
}

void SparqlAnalyzer::analyzeDescribe(const ast::DescribeQuery& describe, ast::BoundQuery& result) {
    ast::BoundDescribe bound;
    SolutionModifier modifier{"DESCRIBE", describe.describeAll, {}};
    for (const auto& target : describe.targets) {
        if (target->termType == ast::TermType::VARIABLE) {
            auto item = std::make_shared<ast::ProjectionItem>(std::static_pointer_cast<ast::Variable>(target), nullptr);
            item->loc = target->loc;
            modifier.projection.push_back(std::move(item));
        } else {
            bound.iris.push_back(static_cast<const ast::Iri&>(*target).iri);
        }
    }
    if (describe.where) analyzeSolutionModifiers(describe, modifier, result);
    if (result.projection.empty() && bound.iris.empty()) throw SparqlSemanticError("DESCRIBE * requires a variable in the WHERE clause", describe.loc);

    bound.graph = registerGraph(defaultGraph);
    if (result.projection.empty()) {
        result.where = nullptr;
        result.graphs = {bound.graph};
    } else {
        result.graphs = graphs;
    }
    auto scope = context.getUniqueScope("cbd");
    bound.subject = std::make_shared<VariableReference>(scope, "subject", VariableKind::VALUE);
    bound.predicate = std::make_shared<VariableReference>(scope, "predicate", VariableKind::VALUE);
    bound.object = std::make_shared<VariableReference>(scope, "object", VariableKind::VALUE);
    result.describe = std::move(bound);
}

void SparqlAnalyzer::analyzeAsk(const ast::AskQuery& ask, ast::BoundQuery& result) {
    if (graphs.empty()) registerGraph(defaultGraph);
    result.graphs = graphs;
    result.ask = true;
    analyzeSolutionModifiers(ask, {"ASK", false, {}}, result);
    result.orderBy.clear();
}

//===----------------------------------------------------------------------===//
// Aggregation, SELECT expressions and solution modifiers
//===----------------------------------------------------------------------===//

void SparqlAnalyzer::analyzeSolutionModifiers(const ast::QueryNode& query, const SolutionModifier& solModifier, ast::BoundQuery& result) {
    static const ast::SolutionModifier noModifier;
    const auto& modifier = query.solutionModifier ? *query.solutionModifier : noModifier;
    result.limit = modifier.limit;
    result.offset = modifier.offset;

    bool aggregates = !modifier.groupBy.empty() || !modifier.having.empty();
    for (const auto& item : solModifier.projection) aggregates |= item->expression && containsAggregate(*item->expression);
    for (const auto& condition : modifier.orderBy) aggregates |= containsAggregate(*condition->expression);
    auto notGrouped = [](const std::string& name, const std::string& where, const location& loc) {
        return SparqlSemanticError("variable ?" + name + " " + where + " is neither grouped (GROUP BY) nor aggregated", loc);
    };

    VariableMapping visible;
    if (aggregates) {
        if (solModifier.projectAll) throw SparqlSemanticError(solModifier.name + " * is not allowed together with GROUP BY, HAVING or aggregates", query.loc);
        result.aggregation = analyzeGrouping(modifier, query.loc, visible);
        for (const auto& condition : modifier.having) {
            result.aggregation->having.push_back(bindExpression(condition, visible, result.aggregation.get()));
        }
    } else {
        for (const auto& variable : context.definedVariables()) visible[variable->name] = variable;
    }

    std::set<std::string> projected;
    std::string selectScope;
    for (const auto& item : solModifier.projection) {
        const auto& name = item->variable->name;
        if (item->expression) {
            if (projected.count(name)) throw SparqlSemanticError("SELECT alias ?" + name + " is already projected", item->variable->loc);
            if (visible.count(name) || context.lookup(name)) throw SparqlSemanticError("SELECT alias ?" + name + " is already in scope", item->variable->loc);
            auto bound = bindExpression(item->expression, visible, result.aggregation.get());
            forEachVariable(*bound.expression, [&](const std::string& variable) {
                if (aggregates && !bound.resolution.count(variable)) throw notGrouped(variable, "in the SELECT expression for ?" + name, item->loc);
            });
            if (const auto* variable = variableOf(*bound.expression); variable && variable->name.starts_with('#')) {
                visible[name] = bound.resolution.at(variable->name);
            } else {
                if (selectScope.empty()) selectScope = context.getUniqueScope("select");
                auto target = std::make_shared<VariableReference>(selectScope, name, VariableKind::BINDING);
                result.selectExpressions.push_back({target, std::move(bound)});
                visible[name] = target;
            }
        }
        projected.insert(name);
    }

    if (solModifier.projectAll) {
        for (const auto& variable : context.definedVariables()) result.projection.push_back({variable->name, variable});
    }
    for (const auto& item : solModifier.projection) {
        const auto& name = item->variable->name;
        auto it = visible.find(name);
        if (it == visible.end()) {
            if (aggregates) throw notGrouped(name, "is projected but", item->loc);
            throw SparqlSemanticError((solModifier.name == "DESCRIBE" ? "described" : "selected") + std::string(" variable ?") + name + " is not bound in the WHERE clause", item->loc);
        }
        result.projection.push_back({name, it->second});
    }

    std::string keyScope;
    for (size_t i = 0; i < modifier.orderBy.size(); i++) {
        const auto& condition = *modifier.orderBy[i];
        ast::BoundOrderKey key;
        key.loc = condition.loc;
        key.descending = condition.orderType == ast::OrderType::DESCENDING;
        if (const auto* variable = variableOf(*condition.expression)) {
            auto it = visible.find(variable->name);
            if (it == visible.end()) {
                if (aggregates) throw notGrouped(variable->name, "in ORDER BY", condition.loc);
                throw SparqlSemanticError("ORDER BY variable ?" + variable->name + " is not bound in the WHERE clause", condition.loc);
            }
            key.column = it->second;
        } else {
            if (keyScope.empty()) keyScope = context.getUniqueScope("orderby");
            key.column = std::make_shared<VariableReference>(keyScope, "key" + std::to_string(i), VariableKind::VALUE);
            auto bound = bindExpression(condition.expression, visible, result.aggregation.get());
            key.expression = std::move(bound.expression);
            key.resolution = std::move(bound.resolution);
        }
        result.orderBy.push_back(std::move(key));
    }
}

std::shared_ptr<ast::BoundAggregation> SparqlAnalyzer::analyzeGrouping(const ast::SolutionModifier& modifier, const location& loc, VariableMapping& visible) {
    auto aggregation = std::make_shared<ast::BoundAggregation>();
    aggregation->loc = modifier.groupBy.empty() ? loc : modifier.groupBy.front()->loc;
    aggregation->solution = context.definedVariables();
    aggregationScope = context.getUniqueScope("aggr");

    for (const auto& condition : modifier.groupBy) {
        const auto& expression = condition->expression;
        rejectAggregates(*expression, "GROUP BY");
        std::shared_ptr<VariableReference> key;
        std::string name;
        if (condition->alias) {
            name = condition->alias->name;
            if (context.lookup(name)) throw SparqlSemanticError("GROUP BY alias ?" + name + " is already in scope in the WHERE clause", condition->alias->loc);
            if (visible.count(name)) throw SparqlSemanticError("GROUP BY alias ?" + name + " is defined twice", condition->alias->loc);
            key = computeArgument(*aggregation, expression, VariableKind::BINDING, "key");
        } else if (const auto* variable = variableOf(*expression)) {
            name = variable->name;
            if (visible.count(name)) continue;
            key = context.lookup(name);
            if (!key) key = computeArgument(*aggregation, expression, VariableKind::BINDING, "key");
        } else {
            key = computeArgument(*aggregation, expression, VariableKind::BINDING, "key");
        }
        if (std::find(aggregation->groupKeys.begin(), aggregation->groupKeys.end(), key) == aggregation->groupKeys.end()) aggregation->groupKeys.push_back(key);
        if (!name.empty()) visible[name] = key;
    }
    return aggregation;
}

std::shared_ptr<VariableReference> SparqlAnalyzer::computeArgument(ast::BoundAggregation& aggregation, const std::shared_ptr<ast::Expression>& expression, VariableKind kind, const std::string& prefix) {
    for (const auto& computation : aggregation.arguments) {
        if (computation.target->kind == kind && sameExpression(*computation.value.expression, *expression)) return computation.target;
    }
    auto target = std::make_shared<VariableReference>(aggregationScope, prefix + std::to_string(aggregation.arguments.size()), kind);
    aggregation.arguments.push_back({target, {expression, resolve(*expression, {}, true)}});
    return target;
}

std::shared_ptr<VariableReference> SparqlAnalyzer::bindAggregate(ast::BoundAggregation& aggregation, const ast::AggregateExpression& aggregate) {
    ast::BoundAggregate bound;
    bound.loc = aggregate.loc;
    bound.function = aggregate.aggregateType;
    bound.distinct = aggregate.distinct;
    if (aggregate.aggregateType == ast::AggregateType::GROUP_CONCAT) bound.separator = aggregate.separator.value_or(" ");
    if (const auto& argument = aggregate.argument) {
        if (containsAggregate(*argument)) throw SparqlSemanticError("aggregates must not be nested", argument->loc);
        if (const auto* variable = variableOf(*argument)) {
            bound.argument = context.lookup(variable->name);
            if (!bound.argument) bound.argument = computeArgument(aggregation, argument, VariableKind::BINDING, "arg");
        } else {
            bool poisons = aggregate.aggregateType == ast::AggregateType::SUM || aggregate.aggregateType == ast::AggregateType::AVG;
            bound.argument = computeArgument(aggregation, argument, poisons ? VariableKind::VALUE : VariableKind::BINDING, "arg");
        }
    }
    for (const auto& existing : aggregation.aggregates) {
        if (existing.function == bound.function && existing.distinct == bound.distinct && existing.separator == bound.separator && existing.argument == bound.argument) return existing.result;
    }
    bool nullable = bound.function == ast::AggregateType::MIN || bound.function == ast::AggregateType::MAX || bound.function == ast::AggregateType::SAMPLE;
    bound.result = std::make_shared<VariableReference>(aggregationScope, "agg" + std::to_string(aggregation.aggregates.size()), nullable ? VariableKind::NULLABLE_VALUE : VariableKind::VALUE);
    aggregation.aggregates.push_back(bound);
    return bound.result;
}

ast::BoundExpression SparqlAnalyzer::bindExpression(const std::shared_ptr<ast::Expression>& expression, const VariableMapping& visible, ast::BoundAggregation* aggregation) {
    ast::BoundExpression result;
    result.expression = rewrite(expression, [&](const std::shared_ptr<ast::Expression>& node) -> std::shared_ptr<ast::Expression> {
        if (node->exprClass != ast::ExpressionClass::AGGREGATE) return nullptr;
        assert(aggregation && "aggregate outside of an aggregation");
        auto column = bindAggregate(*aggregation, static_cast<const ast::AggregateExpression&>(*node));
        // '#' cannot occur in a SPARQL variable name
        std::string name = "#" + column->name;
        result.resolution[name] = column;
        return variableExpression(name, node->loc);
    });
    forEachVariable(*result.expression, [&](const std::string& name) {
        if (result.resolution.count(name)) return;
        if (auto it = visible.find(name); it != visible.end()) result.resolution[name] = it->second;
    });
    return result;
}

//===----------------------------------------------------------------------===//
// Graph sources
//===----------------------------------------------------------------------===//

std::shared_ptr<ast::GraphReference> SparqlAnalyzer::registerGraph(const std::string& iri) {
    if (auto it = graphsByIri.find(iri); it != graphsByIri.end()) 
        return it->second;
    bool isLoaded = environment.loadedGraphs && environment.loadedGraphs->contains(iri);
    std::string alias = isLoaded ? environment.loadedGraphs->at(iri) : uriAlias(iri);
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
            case ast::GraphPatternType::TRUTH:
                result->elements.push_back(analyzeTruth(as<ast::TruthGraphPattern>(*element)));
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
        if (truthDepth > 0) throw SparqlUnsupportedError("property paths inside TRUTH OF blocks are not supported", triple.path->loc);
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
                result.variable = std::make_shared<VariableReference>(variableScope, name, VariableKind::BINDING);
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
            auto column = std::make_shared<VariableReference>(scope, name, VariableKind::BINDING);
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
// TRUTH OF
//===----------------------------------------------------------------------===//

std::shared_ptr<ast::BoundTruth> SparqlAnalyzer::analyzeTruth(const ast::TruthGraphPattern& truth) {
    auto result = std::make_shared<ast::BoundTruth>(truth.loc);
    if (truth.hedge) {
        if (truth.hedge->hedgeType == ast::HedgeType::CUSTOM)
            throw SparqlUnsupportedError("hedge <" + static_cast<const ast::Iri&>(*truth.hedge->iri).iri + "> is not supported", truth.hedge->loc);
        result->hedge = truth.hedge->hedgeType;
    }
    if (truth.tnorm) {
        const auto& iri = static_cast<const ast::Iri&>(*truth.tnorm).iri;
        if (iri != ast::kProductTNormIri)
            throw SparqlUnsupportedError("t-norm <" + iri + "> is not supported", truth.tnorm->loc);
        result->tnorm = ast::TNormType::PRODUCT;
    }

    const ast::Variable* target = nullptr;
    if (!truth.target) {
        assert(truthDepth > 0 && "the canonicalizer removes TRUTH OF without a target outside of TRUTH OF blocks");
    } else if (truth.target->termType == ast::TermType::VARIABLE) {
        target = static_cast<const ast::Variable*>(truth.target.get());
        if (groups.back().bound.count(target->name))
            throw SparqlSemanticError("TRUTH OF target ?" + target->name + " is already in scope in its group graph pattern", target->loc);
        if (context.lookup(target->name))
            throw SparqlUnsupportedError("TRUTH OF target ?" + target->name + " is also bound outside of its group graph pattern (not supported yet)", target->loc);
    } else {
        result->threshold = parseThreshold(static_cast<const ast::Literal&>(*truth.target));
    }

    truthDepth++;
    result->pattern = analyzeGroup(*truth.pattern, ast::GroupKind::FUZZY, truth.pattern->loc, {});
    truthDepth--;

    auto& state = groups.back();
    for (const auto& [name, variable] : result->pattern->produced) state.bound.insert(name);
    state.certain.insert(result->pattern->certain.begin(), result->pattern->certain.end());
    if (target) {
        if (context.lookup(target->name))
            throw SparqlSemanticError("TRUTH OF target ?" + target->name + " must not be used inside of its own block", target->loc);
        result->target = std::make_shared<VariableReference>(context.getUniqueScope("truth"), target->name, VariableKind::BINDING);
        context.define(result->target);
        state.bound.insert(target->name);
        state.certain.insert(target->name);
    }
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
    rejectAggregates(*filter.constraint, "FILTER");
    auto result = std::make_shared<ast::BoundFilter>(filter.loc, filter.constraint);
    result->resolution = resolve(*filter.constraint, visible, false);
    return result;
}

std::shared_ptr<ast::BoundExtend> SparqlAnalyzer::analyzeBind(const ast::BindPattern& bind) {
    const auto& name = bind.variable->name;
    rejectAggregates(*bind.expression, "BIND");
    auto& state = groups.back();
    if (state.bound.count(name)) 
        throw SparqlSemanticError("BIND target ?" + name + " is already in scope in its group graph pattern", bind.variable->loc);
    if (context.lookup(name)) 
        throw SparqlUnsupportedError("BIND target ?" + name + " is also bound outside of its group graph pattern (not supported yet)", bind.variable->loc);
    auto result = std::make_shared<ast::BoundExtend>(bind.loc, bind.expression);
    result->resolution = resolve(*bind.expression, state.bound, false);
    result->target = std::make_shared<VariableReference>(context.getUniqueScope("bind"), name, VariableKind::BINDING);
    context.define(result->target);
    state.bound.insert(name);
    return result;
}

} // namespace gengodb::sparql
