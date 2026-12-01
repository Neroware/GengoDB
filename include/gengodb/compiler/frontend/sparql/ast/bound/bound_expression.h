#ifndef GENGODB_COMPILER_FRONTEND_SPARQL_AST_BOUND_BOUND_EXPRESSION_H
#define GENGODB_COMPILER_FRONTEND_SPARQL_AST_BOUND_BOUND_EXPRESSION_H

#include "gengodb/compiler/frontend/sparql/generated/location.hh"
#include "gengodb/semantics/Datatypes.h"

#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace gengodb::sparql::algebra {

enum class VarType : uint8_t {
    BINDING,             // !gpm.variable_binding
    NULLABLE_BINDING,    // !db.nullable<!gpm.variable_binding> (only for UNION branches)
    COMPUTED,            // !db.nullable<!variant.variant>
    VALUE,               // !variant.variant
};

struct VarRef {
    std::string scope;
    std::string name;
    VarType type = VarType::BINDING;

    std::string str() const { return scope + "." + name; }
    bool operator==(const VarRef& other) const { return scope == other.scope && name == other.name; }
};

class VarMap {
    public:
    void add(const std::string& name, VarRef ref);
    const VarRef* lookup(const std::string& name) const;
    bool contains(const std::string& name) const { return lookup(name) != nullptr; }
    const std::vector<std::pair<std::string, VarRef>>& entries() const { return vars; }

    private:
    std::vector<std::pair<std::string, VarRef>> vars;
};

enum class ExprType : uint8_t {
    VARIABLE,
    LITERAL,
    NOT,
    AND,
    OR,
    COMPARE,
    ARITH,
    NEGATE,
    FUNCTION,
    CAST,
    AGGREGATE,
};

class Expr {
    public:
    explicit Expr(ExprType type) : type(type) {}
    virtual ~Expr() = default;

    ExprType type;
    location loc;
};
using ExprPtr = std::shared_ptr<Expr>;

class VariableExpr : public Expr {
    public:
    static constexpr ExprType cType = ExprType::VARIABLE;
    explicit VariableExpr(std::string name) : Expr(cType), name(std::move(name)) {}

    std::string name;
    std::optional<VarRef> ref;
};

class LiteralExpr : public Expr {
    public:
    static constexpr ExprType cType = ExprType::LITERAL;
    LiteralExpr(std::string lexicalForm, semantics::xsd::Type xsdType) : Expr(cType), lexicalForm(std::move(lexicalForm)), xsdType(xsdType) {}

    std::string lexicalForm;
    semantics::xsd::Type xsdType;
    std::string datatypeIri;
};

class NotExpr : public Expr {
    public:
    static constexpr ExprType cType = ExprType::NOT;
    explicit NotExpr(ExprPtr operand) : Expr(cType), operand(std::move(operand)) {}

    ExprPtr operand;
};

//! AND / OR, distinguished by type
class ConjunctionExpr : public Expr {
    public:
    ConjunctionExpr(ExprType type, std::vector<ExprPtr> operands) : Expr(type), operands(std::move(operands)) {}

    std::vector<ExprPtr> operands;
};

enum class CompareOp : uint8_t { EQ,
                                 NEQ,
                                 LT,
                                 LTE,
                                 GT,
                                 GTE };
class CompareExpr : public Expr {
    public:
    static constexpr ExprType cType = ExprType::COMPARE;
    CompareExpr(CompareOp op, ExprPtr lhs, ExprPtr rhs) : Expr(cType), op(op), lhs(std::move(lhs)), rhs(std::move(rhs)) {}

    CompareOp op;
    ExprPtr lhs, rhs;
};

enum class ArithOp : uint8_t { ADD,
                               SUB,
                               MUL,
                               DIV };
class ArithExpr : public Expr {
    public:
    static constexpr ExprType cType = ExprType::ARITH;
    ArithExpr(ArithOp op, ExprPtr lhs, ExprPtr rhs) : Expr(cType), op(op), lhs(std::move(lhs)), rhs(std::move(rhs)) {}

    ArithOp op;
    ExprPtr lhs, rhs;
};

class NegateExpr : public Expr {
    public:
    static constexpr ExprType cType = ExprType::NEGATE;
    explicit NegateExpr(ExprPtr operand) : Expr(cType), operand(std::move(operand)) {}

    ExprPtr operand;
};

class FunctionExpr : public Expr {
    public:
    static constexpr ExprType cType = ExprType::FUNCTION;
    FunctionExpr(std::string name, std::vector<ExprPtr> args) : Expr(cType), name(std::move(name)), args(std::move(args)) {}

    std::string name;
    std::vector<ExprPtr> args;
};

class CastExpr : public Expr {
    public:
    static constexpr ExprType cType = ExprType::CAST;
    CastExpr(ExprPtr operand, std::optional<semantics::xsd::Type> targetType, bool isLangCast)
        : Expr(cType), operand(std::move(operand)), targetType(targetType), isLangCast(isLangCast) {}

    ExprPtr operand;
    std::optional<semantics::xsd::Type> targetType;
    bool isLangCast;
};

enum class AggFn : uint8_t { COUNT,
                             SUM,
                             AVG,
                             MIN,
                             MAX,
                             SAMPLE,
                             GROUP_CONCAT };
const char* aggFnName(AggFn fn);

class AggregateExpr : public Expr {
    public:
    static constexpr ExprType cType = ExprType::AGGREGATE;
    AggregateExpr(AggFn fn, bool distinct, ExprPtr arg) : Expr(cType), fn(fn), distinct(distinct), arg(std::move(arg)) {}

    AggFn fn;
    bool distinct;
    ExprPtr arg;
    std::string separator = " ";

    std::string key() const;
};

std::string exprKey(const Expr& expr);
std::string dump(const Expr& expr);

template <class F>
void forEachVariable(const Expr& expr, F&& f, bool enterAggregates = false) {
    switch (expr.type) {
        case ExprType::VARIABLE: f(static_cast<const VariableExpr&>(expr)); return;
        case ExprType::LITERAL: return;
        case ExprType::AGGREGATE: {
            const auto& agg = static_cast<const AggregateExpr&>(expr);
            if (enterAggregates && agg.arg) forEachVariable(*agg.arg, f, enterAggregates);
            return;
        }
        case ExprType::NOT: forEachVariable(*static_cast<const NotExpr&>(expr).operand, f, enterAggregates); return;
        case ExprType::NEGATE: forEachVariable(*static_cast<const NegateExpr&>(expr).operand, f, enterAggregates); return;
        case ExprType::CAST: forEachVariable(*static_cast<const CastExpr&>(expr).operand, f, enterAggregates); return;
        case ExprType::AND:
        case ExprType::OR:
            for (const auto& op : static_cast<const ConjunctionExpr&>(expr).operands) forEachVariable(*op, f, enterAggregates);
            return;
        case ExprType::FUNCTION:
            for (const auto& op : static_cast<const FunctionExpr&>(expr).args) forEachVariable(*op, f, enterAggregates);
            return;
        case ExprType::COMPARE: {
            const auto& cmp = static_cast<const CompareExpr&>(expr);
            forEachVariable(*cmp.lhs, f, enterAggregates);
            forEachVariable(*cmp.rhs, f, enterAggregates);
            return;
        }
        case ExprType::ARITH: {
            const auto& arith = static_cast<const ArithExpr&>(expr);
            forEachVariable(*arith.lhs, f, enterAggregates);
            forEachVariable(*arith.rhs, f, enterAggregates);
            return;
        }
    }
}

} // namespace gengodb::sparql::algebra

#endif // GENGODB_COMPILER_FRONTEND_SPARQL_AST_BOUND_BOUND_EXPRESSION_H
