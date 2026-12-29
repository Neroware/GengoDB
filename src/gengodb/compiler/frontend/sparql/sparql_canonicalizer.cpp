#include "gengodb/compiler/frontend/sparql/sparql_canonicalizer.h"

#include "gengodb/compiler/frontend/sparql/frontend_error.h"
#include "gengodb/runtime/GraphData.h"

#include <algorithm>
#include <cassert>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace gengodb::sparql {
namespace {

template <class T, class... Args>
std::shared_ptr<T> node(const location& loc, Args&&... args) {
    auto result = std::make_shared<T>(std::forward<Args>(args)...);
    result->loc = loc;
    return result;
}
template <class T>
const T& as(const ast::GraphPattern& pattern) {
    assert(pattern.patternType == T::cType);
    return static_cast<const T&>(pattern);
}
bool isInlineableGroup(const ast::GroupGraphPattern& group) {
    return std::all_of(group.elements.begin(), group.elements.end(), [](const auto& element) {
        return element->patternType == ast::GraphPatternType::TRIPLES_BLOCK || element->patternType == ast::GraphPatternType::GROUP ||
            element->patternType == ast::GraphPatternType::UNION;
   });
}
bool isConjunction(const ast::Expression& expression) {
    return expression.exprClass == ast::ExpressionClass::CONJUNCTION && expression.type == ast::ExpressionType::CONJUNCTION_AND;
}
SparqlUnsupportedError unsupportedPath(const std::string& what, const location& loc) {
    return SparqlUnsupportedError("unsupported property path: " + what, loc);
}
void collectBindTargets(const ast::GraphPattern& pattern, std::set<std::string>& targets) {
    switch (pattern.patternType) {
        case ast::GraphPatternType::GROUP:
            for (const auto& element : as<ast::GroupGraphPattern>(pattern).elements)
                collectBindTargets(*element, targets);
            return;
        case ast::GraphPatternType::OPTIONAL:
            collectBindTargets(*as<ast::OptionalGraphPattern>(pattern).pattern, targets);
            return;
        case ast::GraphPatternType::UNION:
            for (const auto& branch : as<ast::UnionGraphPattern>(pattern).branches)
                collectBindTargets(*branch, targets);
            return;
        case ast::GraphPatternType::GRAPH:
            collectBindTargets(*as<ast::GraphGraphPattern>(pattern).pattern, targets);
            return;
        case ast::GraphPatternType::TRUTH: {
            const auto& truth = as<ast::TruthGraphPattern>(pattern);
            if (truth.target && truth.target->termType == ast::TermType::VARIABLE)
                targets.insert(static_cast<const ast::Variable&>(*truth.target).name);
            collectBindTargets(*truth.pattern, targets);
            return;
        }
        case ast::GraphPatternType::BIND:
            targets.insert(as<ast::BindPattern>(pattern).variable->name);
            return;
        case ast::GraphPatternType::TRIPLES_BLOCK:
        case ast::GraphPatternType::FILTER:
            return;
    }
}
std::optional<ast::HedgeType> builtinHedge(const std::string& iri) {
    const std::string fuzzyNamespace = ast::kFuzzyRdfNamespace;
    if (!iri.starts_with(fuzzyNamespace)) return std::nullopt;
    auto name = iri.substr(fuzzyNamespace.size());
    if (name == "Very") return ast::HedgeType::VERY;
    if (name == "Extremely") return ast::HedgeType::EXTREMELY;
    if (name == "MoreOrLess") return ast::HedgeType::MORE_OR_LESS;
    if (name == "Not") return ast::HedgeType::NOT;
    return std::nullopt;
}
bool usesAny(const ast::TriplePattern& triple, const std::set<std::string>& variables) {
    for (const auto* term : {triple.subject.get(), triple.predicate.get(), triple.object.get()}) {
        if (term && term->termType == ast::TermType::VARIABLE && variables.count(static_cast<const ast::Variable&>(*term).name)) return true;
    }
    return false;
}

} // namespace

//===----------------------------------------------------------------------===//
// Query
//===----------------------------------------------------------------------===//

void SparqlCanonicalizer::canonicalize(ast::QueryNode& query, const DatasetEnvironment& environment) {
    terms = std::make_unique<TermResolver>(query.prologue.get());
    anonymousBlankNodes.clear();
    truthDepth = 0;

    if (query.datasetClauses.empty()) namedGraphs = environment.namedGraphs;
    else namedGraphs.emplace();
    for (auto& clause : query.datasetClauses) {
        auto iri = resolve(*clause->iri);
        if (clause->named) namedGraphs->insert(iri->iri);
        clause->iri = std::move(iri);
    }
    bool needsWhere = true;
    switch (query.queryType) {
        case ast::QueryType::SELECT:
            for (auto& item : static_cast<ast::SelectQuery&>(query).projection) {
                if (item->expression) canonicalizeExpression(*item->expression);
            }
            break;
        case ast::QueryType::DESCRIBE: {
            auto& describe = static_cast<ast::DescribeQuery&>(query);
            canonicalizeTargets(describe);
            needsWhere = describe.describeAll || std::any_of(describe.targets.begin(), describe.targets.end(), [](const auto& target) {
                return target->termType == ast::TermType::VARIABLE;
            });
            break;
        }
        case ast::QueryType::ASK:
            break;
    }
    if (const auto& modifier = query.solutionModifier) {
        for (auto& condition : modifier->groupBy)
            canonicalizeExpression(*condition->expression);
        for (auto& condition : modifier->having)
            canonicalizeExpression(*condition);
        for (auto& condition : modifier->orderBy)
            canonicalizeExpression(*condition->expression);
    }
    if (query.where) query.where = canonicalizeGroup(*query.where, nullptr, true);
    if (query.where && query.where->elements.empty() && query.queryType != ast::QueryType::ASK) query.where = nullptr;
    if (!query.where && needsWhere) throw SparqlUnsupportedError("the WHERE clause contains no graph patterns", query.loc);
    assert((!query.where || isCanonical(*query.where)) && "canonicalization did not produce the normal form");
}

void SparqlCanonicalizer::canonicalizeTargets(ast::DescribeQuery& describe) {
    std::set<std::pair<ast::TermType, std::string>> seen;
    std::vector<std::shared_ptr<ast::Term>> targets;
    for (const auto& target : describe.targets) {
        auto term = canonicalizeTerm(target);
        const auto& name = term->termType == ast::TermType::VARIABLE ? static_cast<const ast::Variable&>(*term).name : static_cast<const ast::Iri&>(*term).iri;
        if (seen.insert({term->termType, name}).second) targets.push_back(std::move(term));
    }
    describe.targets = std::move(targets);
}

//===----------------------------------------------------------------------===//
// Group graph patterns
//===----------------------------------------------------------------------===//

std::shared_ptr<ast::GroupGraphPattern> SparqlCanonicalizer::canonicalizeGroup(const ast::GroupGraphPattern& group, const std::shared_ptr<ast::Term>& graph, bool flatten) {
    auto result = node<ast::GroupGraphPattern>(group.loc);

    std::shared_ptr<ast::TriplesBlock> triples;
    std::vector<std::shared_ptr<ast::GraphPattern>> subPatterns;
    std::set<std::string> subPatternBinds;
    std::vector<std::shared_ptr<ast::GraphPattern>> filters;

    auto flushSegment = [&]() {
        if (triples) result->elements.push_back(std::move(triples));
        triples = nullptr;
        for (auto& subPattern : subPatterns) result->elements.push_back(std::move(subPattern));
        subPatterns.clear();
        subPatternBinds.clear();
    };
    auto addTriple = [&](std::shared_ptr<ast::TriplePattern> triple, const location& loc) {
        if (usesAny(*triple, subPatternBinds)) flushSegment();
        if (!triples) triples = node<ast::TriplesBlock>(loc);
        triples->triples.push_back(std::move(triple));
    };
    auto addSubPattern = [&](std::shared_ptr<ast::GraphPattern> subPattern) {
        collectBindTargets(*subPattern, subPatternBinds);
        subPatterns.push_back(std::move(subPattern));
    };
    auto addSubGroup = [&](std::shared_ptr<ast::GroupGraphPattern> subGroup) {
        if (subGroup->elements.empty()) return;
        if (!isInlineableGroup(*subGroup)) {
            addSubPattern(std::move(subGroup));
            return;
        }
        for (auto& element : subGroup->elements) {
            if (element->patternType == ast::GraphPatternType::TRIPLES_BLOCK) {
                for (auto& triple : static_cast<ast::TriplesBlock&>(*element).triples) 
                    addTriple(std::move(triple), element->loc);
            } else {
                addSubPattern(std::move(element));
            }
        }
    };

    for (const auto& element : group.elements) {
        switch (element->patternType) {
            case ast::GraphPatternType::TRIPLES_BLOCK:
                for (const auto& triple : as<ast::TriplesBlock>(*element).triples) 
                    addTriple(canonicalizeTriple(*triple, graph), element->loc);
                break;
            case ast::GraphPatternType::GROUP:
                addSubGroup(canonicalizeGroup(as<ast::GroupGraphPattern>(*element), graph, true));
                break;
            case ast::GraphPatternType::GRAPH: {
                const auto& graphPattern = as<ast::GraphGraphPattern>(*element);
                if (!TermResolver::isIri(*graphPattern.graph)) throw SparqlUnsupportedError("GRAPH with a variable is not supported", graphPattern.graph->loc);
                auto iri = resolve(*graphPattern.graph);
                bool available = !namedGraphs || namedGraphs->contains(iri->iri);
                addSubGroup(available ? canonicalizeGroup(*graphPattern.pattern, iri, true) : canonicalizeMissingGraph(*graphPattern.pattern));
                break;
            }
            case ast::GraphPatternType::UNION: {
                std::vector<std::shared_ptr<ast::GroupGraphPattern>> branches;
                for (const auto& branch : as<ast::UnionGraphPattern>(*element).branches) {
                auto canonicalBranch = canonicalizeGroup(*branch, graph, true);
                if (canonicalBranch->elements.empty()) throw SparqlUnsupportedError("empty UNION branches are not supported", branch->loc);
                branches.push_back(std::move(canonicalBranch));
                }
                addSubPattern(node<ast::UnionGraphPattern>(element->loc, std::move(branches)));
                break;
            }
            case ast::GraphPatternType::OPTIONAL: {
                auto optionalGroup = canonicalizeGroup(*as<ast::OptionalGraphPattern>(*element).pattern, graph, false);
                if (optionalGroup->elements.empty()) break;
                flushSegment();
                result->elements.push_back(node<ast::OptionalGraphPattern>(element->loc, std::move(optionalGroup)));
                break;
            }
            case ast::GraphPatternType::TRUTH: {
                const auto& truth = as<ast::TruthGraphPattern>(*element);
                auto hedge = canonicalizeHedge(truth.hedge);
                std::shared_ptr<ast::Term> tnorm = truth.tnorm ? resolve(*truth.tnorm) : nullptr;
                if (!truth.target && truthDepth == 0) {
                    addSubGroup(canonicalizeGroup(*truth.pattern, graph, true));
                    break;
                }
                truthDepth++;
                auto truthGroup = canonicalizeGroup(*truth.pattern, graph, true);
                truthDepth--;
                if (truthGroup->elements.empty()) throw SparqlUnsupportedError("empty TRUTH OF blocks are not supported", element->loc);
                flushSegment();
                result->elements.push_back(node<ast::TruthGraphPattern>(element->loc, truth.target, std::move(hedge), std::move(tnorm), std::move(truthGroup)));
                break;
            }
            case ast::GraphPatternType::BIND: {
                const auto& bind = as<ast::BindPattern>(*element);
                canonicalizeExpression(*bind.expression);
                flushSegment();
                result->elements.push_back(node<ast::BindPattern>(element->loc, bind.expression, bind.variable));
                break;
            }
            case ast::GraphPatternType::FILTER: {
                const auto& filter = as<ast::FilterPattern>(*element);
                canonicalizeExpression(*filter.constraint);
                splitConjunction(filter.constraint, element->loc, filters);
                break;
            }
        }
    }
    flushSegment();
    for (auto& filter : filters) result->elements.push_back(std::move(filter));

    if (flatten && result->elements.size() == 1 && result->elements.front()->patternType == ast::GraphPatternType::GROUP) {
        return std::static_pointer_cast<ast::GroupGraphPattern>(result->elements.front());
    }
    return result;
}

std::shared_ptr<ast::GroupGraphPattern> SparqlCanonicalizer::canonicalizeMissingGraph(const ast::GroupGraphPattern& pattern) {
    auto emptyGraph = node<ast::Iri>(pattern.loc, lingodb::runtime::kEmptyRdfGraph);
    auto noMatch = node<ast::TriplesBlock>(pattern.loc);
    noMatch->triples.push_back(node<ast::TriplePattern>(pattern.loc, emptyGraph, emptyGraph, nullptr, emptyGraph));
    auto group = node<ast::GroupGraphPattern>(pattern.loc);
    group->elements.push_back(std::move(noMatch));
    group->elements.insert(group->elements.end(), pattern.elements.begin(), pattern.elements.end());
    return canonicalizeGroup(*group, emptyGraph, true);
}

void SparqlCanonicalizer::splitConjunction(const std::shared_ptr<ast::Expression>& expression, const location& loc, std::vector<std::shared_ptr<ast::GraphPattern>>& filters) {
    if (isConjunction(*expression)) {
        for (const auto& child : static_cast<const ast::ConjunctionExpression&>(*expression).children) splitConjunction(child, child->loc, filters);
        return;
    }
    filters.push_back(node<ast::FilterPattern>(loc, expression));
}

//===----------------------------------------------------------------------===//
// Triple patterns and property paths
//===----------------------------------------------------------------------===//

std::shared_ptr<ast::TriplePattern> SparqlCanonicalizer::canonicalizeTriple(const ast::TriplePattern& triple, const std::shared_ptr<ast::Term>& graph) {
    auto subject = canonicalizeTerm(triple.subject);
    auto object = canonicalizeTerm(triple.object);
    std::shared_ptr<ast::Term> predicate;
    std::shared_ptr<ast::PropertyPath> path;

    if (!triple.path) {
        predicate = canonicalizeTerm(triple.predicate);
    } else {
        const ast::PropertyPath* current = triple.path.get();
        bool inverse = false;
        if (current->pathType == ast::PathType::INVERSE) {
            inverse = true;
            current = current->children.front().get();
        }
        std::optional<ast::PathType> modifier;
        if (current->pathType == ast::PathType::ONE_OR_MORE || current->pathType == ast::PathType::ZERO_OR_MORE) {
            modifier = current->pathType;
            current = current->children.front().get();
        }
        std::vector<std::shared_ptr<ast::Iri>> steps;
        std::optional<bool> stepInverse;
        auto addStep = [&](const ast::PropertyPath* step) {
            bool stepInverted = false;
            if (step->pathType == ast::PathType::INVERSE) {
                stepInverted = true;
                step = step->children.front().get();
            }
            if (step->pathType != ast::PathType::PREDICATE) 
                throw unsupportedPath("nested path expressions (sequence '/', '?' or nested modifiers)", triple.path->loc);
            if (stepInverse && *stepInverse != stepInverted) 
                throw unsupportedPath("alternative mixing ^p and p", triple.path->loc);
            stepInverse = stepInverted;
            auto iri = resolve(*step->predicate);
            bool known = std::any_of(steps.begin(), steps.end(), [&](const auto& other) { return other->iri == iri->iri; });
            if (!known) steps.push_back(std::move(iri));
        };
        if (current->pathType == ast::PathType::ALTERNATIVE) {
            if (!modifier) throw unsupportedPath("alternative '|' without + or *", triple.path->loc);
            for (const auto& child : current->children) 
                addStep(child.get());
        } else {
            addStep(current);
        }
        if (inverse != *stepInverse) 
            std::swap(subject, object);
        if (!modifier) {
            predicate = steps.front();
        } else {
            if (subject->termType == ast::TermType::BLANK_NODE || object->termType == ast::TermType::BLANK_NODE) 
                throw unsupportedPath("blank nodes as path ends", triple.path->loc);
            std::vector<std::shared_ptr<ast::PropertyPath>> predicates;
            for (const auto& step : steps) 
                predicates.push_back(node<ast::PropertyPath>(step->loc, step));
            auto body = predicates.size() == 1 ? predicates.front() : 
                node<ast::PropertyPath>(triple.path->loc, ast::PathType::ALTERNATIVE, std::move(predicates));
            path = node<ast::PropertyPath>(triple.path->loc, *modifier, std::vector<std::shared_ptr<ast::PropertyPath>>{std::move(body)});
        }
    }

    for (const auto* term : {subject.get(), predicate.get(), object.get()}) {
        if (term && term->termType == ast::TermType::LITERAL) 
            throw SparqlUnsupportedError("literals in triple patterns are not supported", term->loc);
    }
    auto result = node<ast::TriplePattern>(triple.loc, std::move(subject), std::move(predicate), std::move(path), std::move(object));
    result->graph = graph;
    return result;
}

std::shared_ptr<ast::Term> SparqlCanonicalizer::canonicalizeTerm(const std::shared_ptr<ast::Term>& term) {
    switch (term->termType) {
        case ast::TermType::IRI:
        case ast::TermType::PREFIXED_NAME:
            return resolve(*term);
        case ast::TermType::BLANK_NODE: {
            if (!static_cast<const ast::BlankNode&>(*term).anonymous) return term;
            auto& labelled = anonymousBlankNodes[term.get()];
            if (!labelled) labelled = node<ast::BlankNode>(term->loc, "_anon" + std::to_string(anonymousBlankNodes.size() - 1), false);
            return labelled;
        }
        case ast::TermType::VARIABLE:
        case ast::TermType::LITERAL:
            return term;
    }
    return term;
}

std::shared_ptr<ast::Hedge> SparqlCanonicalizer::canonicalizeHedge(const std::shared_ptr<ast::Hedge>& hedge) {
    if (!hedge || hedge->hedgeType != ast::HedgeType::CUSTOM) return hedge;
    auto iri = resolve(*hedge->iri);
    if (auto builtin = builtinHedge(iri->iri)) return node<ast::Hedge>(hedge->loc, *builtin, nullptr);
    return node<ast::Hedge>(hedge->loc, ast::HedgeType::CUSTOM, std::move(iri));
}

std::shared_ptr<ast::Iri> SparqlCanonicalizer::resolve(const ast::Term& term) {
    return node<ast::Iri>(term.loc, terms->resolveIri(term));
}

//===----------------------------------------------------------------------===//
// Expressions
//===----------------------------------------------------------------------===//

void SparqlCanonicalizer::canonicalizeExpression(ast::Expression& expression) {
    switch (expression.exprClass) {
        case ast::ExpressionClass::TERM: {
            auto& term = static_cast<ast::TermExpression&>(expression).term;
            if (TermResolver::isIri(*term)) {
                term = resolve(*term);
            } else if (term->termType == ast::TermType::LITERAL) {
                auto& literal = static_cast<ast::Literal&>(*term);
                if (literal.datatype) literal.datatype = resolve(*literal.datatype);
            }
            return;
        }
        case ast::ExpressionClass::CONJUNCTION:
            for (auto& child : static_cast<ast::ConjunctionExpression&>(expression).children) 
                canonicalizeExpression(*child);
            return;
        case ast::ExpressionClass::COMPARISON: {
            auto& comparison = static_cast<ast::ComparisonExpression&>(expression);
            canonicalizeExpression(*comparison.left);
            canonicalizeExpression(*comparison.right);
            return;
        }
        case ast::ExpressionClass::OPERATOR:
            for (auto& child : static_cast<ast::OperatorExpression&>(expression).children) 
                canonicalizeExpression(*child);
            return;
        case ast::ExpressionClass::FUNCTION: {
            auto& call = static_cast<ast::FunctionExpression&>(expression);
            if (call.iri) call.iri = resolve(*call.iri);
            for (auto& argument : call.arguments) canonicalizeExpression(*argument);
            return;
        }
        case ast::ExpressionClass::AGGREGATE: {
            auto& aggregate = static_cast<ast::AggregateExpression&>(expression);
            if (aggregate.argument) canonicalizeExpression(*aggregate.argument);
            return;
        }
    }
}

//===----------------------------------------------------------------------===//
// Normal form check
//===----------------------------------------------------------------------===//

namespace {
bool isCanonicalTerm(const ast::Term& term) {
    if (term.termType == ast::TermType::PREFIXED_NAME || term.termType == ast::TermType::LITERAL) 
        return false;
    return term.termType != ast::TermType::BLANK_NODE || !static_cast<const ast::BlankNode&>(term).anonymous;
}
bool isCanonicalPath(const ast::PropertyPath& path) {
    if (path.pathType != ast::PathType::ONE_OR_MORE && path.pathType != ast::PathType::ZERO_OR_MORE) 
        return false;
    const auto& body = *path.children.front();
    auto isPredicate = [](const ast::PropertyPath& step) { 
        return step.pathType == ast::PathType::PREDICATE && step.predicate->termType == ast::TermType::IRI; 
    };
    if (body.pathType == ast::PathType::ALTERNATIVE) {
        return std::all_of(body.children.begin(), body.children.end(), [&](const auto& step) { return isPredicate(*step); });
    }
    return isPredicate(body);
}
bool isCanonicalTriple(const ast::TriplePattern& triple) {
    if (!isCanonicalTerm(*triple.subject) || !isCanonicalTerm(*triple.object)) 
        return false;
    if (triple.graph && triple.graph->termType != ast::TermType::IRI)
        return false;
    return triple.path ? !triple.predicate && isCanonicalPath(*triple.path) : isCanonicalTerm(*triple.predicate);
}
bool isCanonicalHedge(const ast::Hedge& hedge) {
    if (hedge.hedgeType != ast::HedgeType::CUSTOM) return !hedge.iri;
    return hedge.iri->termType == ast::TermType::IRI && !builtinHedge(static_cast<const ast::Iri&>(*hedge.iri).iri);
}

bool isCanonicalGroup(const ast::GroupGraphPattern& group, bool insideTruth) {
    bool segmentStart = true;
    bool inFilters = false;
    std::set<std::string> subPatternBinds;
    auto isCanonicalSubGroup = [insideTruth](const ast::GroupGraphPattern& sub) { 
        return !sub.elements.empty() && isCanonicalGroup(sub, insideTruth); 
    };
    for (const auto& element : group.elements) {
        if (inFilters && element->patternType != ast::GraphPatternType::FILTER) 
            return false;
        switch (element->patternType) {
            case ast::GraphPatternType::TRIPLES_BLOCK: {
                const auto& triples = as<ast::TriplesBlock>(*element).triples;
                if (triples.empty()) 
                    return false;
                if (!segmentStart && !usesAny(*triples.front(), subPatternBinds))
                    return false;
                if (!std::all_of(triples.begin(), triples.end(), [](const auto& triple) { return isCanonicalTriple(*triple); })) 
                    return false;
                segmentStart = false;
                subPatternBinds.clear();
                break;
            }
            case ast::GraphPatternType::GROUP: {
                const auto& sub = as<ast::GroupGraphPattern>(*element);
                if (!isCanonicalSubGroup(sub) || isInlineableGroup(sub)) 
                    return false;
                collectBindTargets(sub, subPatternBinds);
                segmentStart = false;
                break;
            }
            case ast::GraphPatternType::UNION: {
                const auto& branches = as<ast::UnionGraphPattern>(*element).branches;
                if (!std::all_of(branches.begin(), branches.end(), [&](const auto& branch) { return isCanonicalSubGroup(*branch); })) 
                    return false;
                collectBindTargets(*element, subPatternBinds);
                segmentStart = false;
                break;
            }
            case ast::GraphPatternType::OPTIONAL:
                if (!isCanonicalSubGroup(*as<ast::OptionalGraphPattern>(*element).pattern)) 
                    return false;
                segmentStart = true;
                subPatternBinds.clear();
                break;
            case ast::GraphPatternType::TRUTH: {
                const auto& truth = as<ast::TruthGraphPattern>(*element);
                if (!truth.target && !insideTruth)
                    return false;
                if (truth.tnorm && truth.tnorm->termType != ast::TermType::IRI)
                    return false;
                if (truth.pattern->elements.empty() || !isCanonicalGroup(*truth.pattern, true) || (truth.hedge && !isCanonicalHedge(*truth.hedge)))
                    return false;
                segmentStart = true;
                subPatternBinds.clear();
                break;
            }
            case ast::GraphPatternType::BIND:
                segmentStart = true;
                subPatternBinds.clear();
                break;
            case ast::GraphPatternType::FILTER:
                if (isConjunction(*as<ast::FilterPattern>(*element).constraint)) 
                    return false;
                inFilters = true;
                break;
            case ast::GraphPatternType::GRAPH:
                return false;
        }
    }
    return true;
}
} // namespace

bool isCanonical(const ast::GroupGraphPattern& group) {
    return isCanonicalGroup(group, false);
}

} // namespace gengodb::sparql
