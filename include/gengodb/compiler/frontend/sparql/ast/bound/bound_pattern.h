#ifndef GENGODB_COMPILER_FRONTEND_SPARQL_AST_BOUND_BOUND_PATTERN_H
#define GENGODB_COMPILER_FRONTEND_SPARQL_AST_BOUND_BOUND_PATTERN_H

#include "gengodb/compiler/frontend/sparql/ast/expression.h"
#include "gengodb/compiler/frontend/sparql/generated/location.hh"
#include "gengodb/compiler/frontend/sparql/variable.h"

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace gengodb::sparql::ast {

using VariableMapping = std::map<std::string, std::shared_ptr<VariableReference>>;

// named graph source
struct GraphReference {
    std::string iri;
    std::string alias;
};

struct BoundTerm {
    enum class Kind : uint8_t {
        VARIABLE,
        IRI,
        BLANK_NODE,
    };
    Kind kind;
    std::string value;
    std::shared_ptr<VariableReference> variable;
    bool isDefinition = false;
};

enum class BoundPatternType : uint8_t {
    TRIPLE,
    PATH,
    GROUP,
    UNION,
    FILTER,
    EXTEND,
};

class BoundPattern {
   public:
   BoundPattern(BoundPatternType type, location loc) : type(type), loc(loc) {}
   virtual ~BoundPattern() = default;

   BoundPatternType type;
   location loc;
};

class BoundTriple : public BoundPattern {
    public:
    static constexpr BoundPatternType cType = BoundPatternType::TRIPLE;
    explicit BoundTriple(location loc) : BoundPattern(cType, loc) {}

    BoundTerm subject, predicate, object;
    std::shared_ptr<GraphReference> graph;
};

class BoundPath : public BoundPattern {
    public:
    static constexpr BoundPatternType cType = BoundPatternType::PATH;
    explicit BoundPath(location loc) : BoundPattern(cType, loc) {}

    BoundTerm subject, object;
    std::vector<std::string> predicates;
    int64_t minLength = 1;
    std::shared_ptr<GraphReference> graph;
};

enum class GroupKind : uint8_t {
    BASIC,
    OPTIONAL,
};

class BoundGroup : public BoundPattern {
    public:
    static constexpr BoundPatternType cType = BoundPatternType::GROUP;
    BoundGroup(location loc, GroupKind kind) 
        : BoundPattern(cType, loc), kind(kind) {}

    GroupKind kind;
    std::vector<std::shared_ptr<BoundPattern>> elements;
    VariableMapping visible;
    VariableMapping produced;
    std::set<std::string> certain;
};

struct UnionMerge {
    struct Column {
        std::shared_ptr<VariableReference> merged;
        std::shared_ptr<VariableReference> left, right;
    };
    std::vector<Column> columns;
};

class BoundUnion : public BoundPattern {
    public:
    static constexpr BoundPatternType cType = BoundPatternType::UNION;
    explicit BoundUnion(location loc) : BoundPattern(cType, loc) {}

    std::vector<std::shared_ptr<BoundGroup>> branches;
    std::vector<UnionMerge> merges;
};

class BoundFilter : public BoundPattern {
    public:
    static constexpr BoundPatternType cType = BoundPatternType::FILTER;
    BoundFilter(location loc, std::shared_ptr<Expression> constraint) 
        : BoundPattern(cType, loc), constraint(std::move(constraint)) {}

    std::shared_ptr<Expression> constraint;
    VariableMapping resolution;
};

class BoundExtend : public BoundPattern {
    public:
    static constexpr BoundPatternType cType = BoundPatternType::EXTEND;
    BoundExtend(location loc, std::shared_ptr<Expression> expression) 
        : BoundPattern(cType, loc), expression(std::move(expression)) {}

    std::shared_ptr<Expression> expression;
    std::shared_ptr<VariableReference> target;
    VariableMapping resolution;
};

struct BoundOrderKey {
    location loc;
    bool descending = false;
    std::shared_ptr<VariableReference> column;
    std::shared_ptr<Expression> expression;
    VariableMapping resolution;
};

struct BoundProjection {
    std::string name;
    std::shared_ptr<VariableReference> variable;
};

class BoundQuery {
    public:
    location loc;
    std::vector<std::shared_ptr<GraphReference>> graphs;
    std::shared_ptr<BoundGroup> where;
    std::vector<BoundProjection> projection;
    bool distinct = false;
    std::vector<BoundOrderKey> orderBy;
    std::optional<uint64_t> limit;
    std::optional<uint64_t> offset;
};

} // namespace gengodb::sparql::ast

#endif // GENGODB_COMPILER_FRONTEND_SPARQL_AST_BOUND_BOUND_PATTERN_H
