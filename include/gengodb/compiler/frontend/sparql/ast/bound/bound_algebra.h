#ifndef GENGODB_COMPILER_FRONTEND_SPARQL_AST_BOUND_BOUND_ALGEBRA_H
#define GENGODB_COMPILER_FRONTEND_SPARQL_AST_BOUND_BOUND_ALGEBRA_H

#include "gengodb/compiler/frontend/sparql/ast/bound/bound_expression.h"

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace gengodb::sparql::algebra {

enum class AlgebraType : uint8_t {
    // graph patterns
    BGP,
    JOIN,
    LEFT_JOIN,
    UNION,
    MINUS,
    FILTER,
    EXTEND,
    UNIT,
    FUZZY_BGP,
    // solution modifiers
    GROUP,
    ORDER_BY,
    DISTINCT,
    SLICE,
    PROJECT,
};

class Node {
    public:
    explicit Node(AlgebraType type) : type(type) {}
    virtual ~Node() = default;

    AlgebraType type;
    location loc;
    // variables visible after this node
    VarMap vars;
};
using NodePtr = std::shared_ptr<Node>;

struct Slot {
    enum class Kind : uint8_t { IRI,
                                VARIABLE,
                                BLANK_NODE };
    Kind kind;
    std::string value;
    bool isDef = false;
    VarRef ref;
};

struct PathStep {
    std::vector<std::string> iris;
    bool inverse = false;
    int64_t minLength = 1;
};

struct BoundTriple {
    Slot subject, predicate, object;
    std::optional<PathStep> path;
    location loc;
};

class BgpNode : public Node {
    public:
    static constexpr AlgebraType cType = AlgebraType::BGP;
    BgpNode() : Node(cType) {}

    std::string graphIri;
    std::string scope;
    std::vector<BoundTriple> triples;
};

class FuzzyBgpNode : public Node {
    public:
    static constexpr AlgebraType cType = AlgebraType::FUZZY_BGP;
    FuzzyBgpNode() : Node(cType) {}

    std::string graphIri;
    std::string scope;
    std::vector<BoundTriple> triples;
    std::string tNormIri;
    std::optional<std::string> hedgeIri;
    std::optional<VarRef> truth;
    std::optional<float> threshold;
};

struct MappingEntry {
    std::string name;
    VarRef out;
    std::optional<VarRef> left;
    std::optional<VarRef> right;
};

class BinaryNode : public Node {
    public:
    BinaryNode(AlgebraType type, NodePtr left, NodePtr right) : Node(type), left(std::move(left)), right(std::move(right)) {}

    NodePtr left, right;
    std::vector<MappingEntry> mapping;
    ExprPtr expr;
};

class FilterNode : public Node {
    public:
    static constexpr AlgebraType cType = AlgebraType::FILTER;
    FilterNode(NodePtr input, std::vector<ExprPtr> exprs, bool having) : Node(cType), input(std::move(input)), exprs(std::move(exprs)), having(having) {}

    NodePtr input;
    std::vector<ExprPtr> exprs;
    bool having;
};

class ExtendNode : public Node {
    public:
    static constexpr AlgebraType cType = AlgebraType::EXTEND;
    ExtendNode(NodePtr input, std::string var, VarRef out, ExprPtr expr, bool selectExpression)
        : Node(cType), input(std::move(input)), var(std::move(var)), out(std::move(out)), expr(std::move(expr)), selectExpression(selectExpression) {}

    NodePtr input;
    std::string var;
    VarRef out;
    ExprPtr expr;
    bool selectExpression;
};

class UnitNode : public Node {
    public:
    static constexpr AlgebraType cType = AlgebraType::UNIT;
    UnitNode() : Node(cType) {}
};

struct GroupKey {
    std::string name;
    ExprPtr expr;
    VarRef out;
};

class GroupNode : public Node {
    public:
    static constexpr AlgebraType cType = AlgebraType::GROUP;
    explicit GroupNode(NodePtr input) : Node(cType), input(std::move(input)) {}

    NodePtr input;
    std::string scope;
    std::vector<GroupKey> keys;
    std::vector<std::shared_ptr<AggregateExpr>> aggregates;
    std::vector<VarRef> aggregateRefs;
};

struct OrderKey {
    ExprPtr expr;
    bool descending = false;
};

class OrderByNode : public Node {
    public:
    static constexpr AlgebraType cType = AlgebraType::ORDER_BY;
    explicit OrderByNode(NodePtr input) : Node(cType), input(std::move(input)) {}

    NodePtr input;
    std::vector<OrderKey> keys;
};

class DistinctNode : public Node {
    public:
    static constexpr AlgebraType cType = AlgebraType::DISTINCT;
    DistinctNode(NodePtr input, std::vector<std::string> projection) : Node(cType), input(std::move(input)), projection(std::move(projection)) {}

    NodePtr input;
    std::vector<std::string> projection;
};

class SliceNode : public Node {
    public:
    static constexpr AlgebraType cType = AlgebraType::SLICE;
    explicit SliceNode(NodePtr input) : Node(cType), input(std::move(input)) {}

    NodePtr input;
    std::optional<uint64_t> offset;
    std::optional<uint64_t> limit;
};

class ProjectNode : public Node {
    public:
    static constexpr AlgebraType cType = AlgebraType::PROJECT;
    ProjectNode(NodePtr input, std::vector<std::string> projection) : Node(cType), input(std::move(input)), projection(std::move(projection)) {}

    NodePtr input;
    std::vector<std::string> projection;
};

std::string dump(const Node& node);

} // namespace gengodb::sparql::algebra

#endif // GENGODB_COMPILER_FRONTEND_SPARQL_AST_BOUND_BOUND_ALGEBRA_H
