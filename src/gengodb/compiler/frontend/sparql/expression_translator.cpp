#include "gengodb/compiler/frontend/sparql/expression_translator.h"

#include "gengodb/compiler/Dialect/GPM/IR/GPMOps.h"
#include "gengodb/compiler/Dialect/Variant/VariantOps.h"
#include "gengodb/compiler/frontend/sparql/frontend_error.h"
#include "gengodb/semantics/Datatypes.h"
#include "gengodb/semantics/RdfGraph.h"
#include "lingodb/compiler/Dialect/DB/IR/DBOps.h"
#include "lingodb/compiler/Dialect/util/UtilOps.h"

#include "mlir/Dialect/Arith/IR/Arith.h"

#include <rdf4cpp/datatypes/xsd/time/DateTime.hpp>

namespace gengodb::sparql {
namespace {
namespace db = lingodb::compiler::dialect::db;
namespace tuples = lingodb::compiler::dialect::tuples;
namespace util = lingodb::compiler::dialect::util;
namespace gpm = gengodb::compiler::dialect::gpm;
namespace variant = gengodb::compiler::dialect::variant;
namespace xsd = gengodb::semantics::xsd;

constexpr std::string_view kXsdNamespace = "http://www.w3.org/2001/XMLSchema#";

xsd::Type datatypeFromIri(const std::string& iri) {
    if (iri == "http://www.w3.org/1999/02/22-rdf-syntax-ns#langString") 
        return xsd::Type::LangString;
    if (!iri.starts_with(kXsdNamespace) || iri.size() == kXsdNamespace.size()) 
        return xsd::Type::AnyLiteralNode;
    return xsd::from_string(iri.substr(kXsdNamespace.size())).value_or(xsd::Type::AnyLiteralNode);
}

xsd::Type foldCastTargetType(xsd::Type t) {
    if (t == xsd::Type::Integer) 
        return xsd::Type::Long;
    if (t == xsd::Type::Decimal) 
        return xsd::Type::Double;
    return t;
}

bool isSupportedCastTarget(xsd::Type t) {
    switch (t) {
        case xsd::Type::Boolean:
        case xsd::Type::Byte:
        case xsd::Type::Short:
        case xsd::Type::Int:
        case xsd::Type::Long:
        case xsd::Type::UnsignedByte:
        case xsd::Type::UnsignedShort:
        case xsd::Type::UnsignedInt:
        case xsd::Type::UnsignedLong:
        case xsd::Type::Float:
        case xsd::Type::Double:
            return true;
        default:
            return false;
    }
}

variant::VariantCmpPredicate toCmpPredicate(ast::ExpressionType type) {
    switch (type) {
        case ast::ExpressionType::COMPARE_EQUAL: return variant::VariantCmpPredicate::eq;
        case ast::ExpressionType::COMPARE_NOTEQUAL: return variant::VariantCmpPredicate::neq;
        case ast::ExpressionType::COMPARE_LESSTHAN: return variant::VariantCmpPredicate::lt;
        case ast::ExpressionType::COMPARE_LESSTHANOREQUALTO: return variant::VariantCmpPredicate::lte;
        case ast::ExpressionType::COMPARE_GREATERTHAN: return variant::VariantCmpPredicate::gt;
        case ast::ExpressionType::COMPARE_GREATERTHANOREQUALTO: return variant::VariantCmpPredicate::gte;
        default: break;
    }
    llvm_unreachable("not a comparison");
}

std::optional<variant::VariantArithPredicate> toArithPredicate(ast::ExpressionType type) {
    switch (type) {
        case ast::ExpressionType::OPERATOR_PLUS: return variant::VariantArithPredicate::add;
        case ast::ExpressionType::OPERATOR_MINUS: return variant::VariantArithPredicate::sub;
        case ast::ExpressionType::OPERATOR_TIMES: return variant::VariantArithPredicate::mul;
        case ast::ExpressionType::OPERATOR_DIVIDE: return variant::VariantArithPredicate::div;
        default: return std::nullopt;
    }
}

const ast::Term* termOf(const ast::Expression& expr) {
    if (expr.exprClass != ast::ExpressionClass::TERM) return nullptr;
    return static_cast<const ast::TermExpression&>(expr).term.get();
}
} // namespace

ExpressionTranslator::ExpressionTranslator(mlir::OpBuilder& builder, const TermResolver& terms, VariableLookup lookup)
    : builder(builder), terms(terms), lookup(std::move(lookup)) {}

mlir::Location ExpressionTranslator::loc(const ast::AstNode& node) {
    return mlir::FileLineColLoc::get(builder.getContext(), "sparql", node.loc.begin.line, node.loc.begin.column);
}

mlir::Value ExpressionTranslator::translateConstraint(const ast::Expression& expr, mlir::Value tuple) {
    auto l = loc(expr);
    switch (expr.exprClass) {
        case ast::ExpressionClass::CONJUNCTION: {
            const auto& conjunction = static_cast<const ast::ConjunctionExpression&>(expr);
            llvm::SmallVector<mlir::Value> values;
            for (const auto& child : conjunction.children) values.push_back(translateConstraint(*child, tuple));
            if (expr.type == ast::ExpressionType::CONJUNCTION_AND) return builder.create<db::AndOp>(l, values);
            return builder.create<db::OrOp>(l, values);
        }
        case ast::ExpressionClass::COMPARISON: {
            const auto& comparison = static_cast<const ast::ComparisonExpression&>(expr);
            mlir::Value lhs = translateValue(*comparison.left, tuple);
            mlir::Value rhs = translateValue(*comparison.right, tuple);
            auto resultType = db::NullableType::get(builder.getContext(), builder.getI1Type());
            return builder.create<variant::CmpOp>(l, resultType, toCmpPredicate(expr.type), lhs, rhs);
        }
        case ast::ExpressionClass::OPERATOR:
            if (expr.type == ast::ExpressionType::OPERATOR_NOT) {
                const auto& op = static_cast<const ast::OperatorExpression&>(expr);
                return builder.create<db::NotOp>(l, translateConstraint(*op.children.front(), tuple));
            }
            break;
        case ast::ExpressionClass::FUNCTION: {
            const auto& call = static_cast<const ast::FunctionExpression&>(expr);
            if (call.isBuiltin()) return translateBuiltinPredicate(call, tuple);
            break;
        }
        default:
            break;
    }
    throw SparqlUnsupportedError("unsupported FILTER expression", expr.loc);
}

mlir::Value ExpressionTranslator::translateBindValue(const ast::Expression& expr, mlir::Value tuple) {
    auto l = loc(expr);
    auto* ctxt = builder.getContext();
    mlir::Value value = translateValue(expr, tuple);
    mlir::Value unspecifiedTag = builder.create<mlir::arith::ConstantIntOp>(l, xsd::to_int32(xsd::Type::Unspecified), 32);
    mlir::Value isUnspecified = builder.create<variant::VariantIsAOp>(l, builder.getI1Type(), value, unspecifiedTag);
    auto nullableVariant = db::NullableType::get(ctxt, variant::VariantType::get(ctxt));
    return builder.create<db::AsNullableOp>(l, nullableVariant, value, isUnspecified);
}

mlir::Value ExpressionTranslator::translateValue(const ast::Expression& expr, mlir::Value tuple) {
    auto l = loc(expr);
    auto variantType = variant::VariantType::get(builder.getContext());
    switch (expr.exprClass) {
        case ast::ExpressionClass::TERM:
            return translateTermValue(*static_cast<const ast::TermExpression&>(expr).term, tuple);
        case ast::ExpressionClass::OPERATOR: {
            const auto& op = static_cast<const ast::OperatorExpression&>(expr);
            if (auto arith = toArithPredicate(expr.type)) {
                mlir::Value lhs = translateValue(*op.children[0], tuple);
                mlir::Value rhs = translateValue(*op.children[1], tuple);
                return builder.create<variant::ArithOp>(l, variantType, *arith, lhs, rhs);
            }
            if (expr.type == ast::ExpressionType::OPERATOR_UNARY_PLUS) return translateValue(*op.children.front(), tuple);
            if (expr.type == ast::ExpressionType::OPERATOR_UNARY_MINUS) {
                mlir::Value operand = translateValue(*op.children.front(), tuple);
                mlir::Value zero = builder.create<variant::CreateScalarOp>(l, variantType, builder.create<mlir::arith::ConstantIntOp>(l, 0, 64));
                return builder.create<variant::ArithOp>(l, variantType, variant::VariantArithPredicate::sub, zero, operand);
            }
            break;
        }
        case ast::ExpressionClass::FUNCTION: {
            const auto& call = static_cast<const ast::FunctionExpression&>(expr);
            if (!call.isBuiltin() || call.builtinName == "STR" || call.builtinName == "LANG") return translateCast(call, tuple);
            break;
        }
        case ast::ExpressionClass::AGGREGATE:
            throw SparqlUnsupportedError("aggregates are not yet supported", expr.loc);
        default:
            break;
    }
    throw SparqlUnsupportedError("unsupported value expression", expr.loc);
}

mlir::Value ExpressionTranslator::translateTermValue(const ast::Term& term, mlir::Value tuple) {
    auto l = loc(term);
    auto variantType = variant::VariantType::get(builder.getContext());
    switch (term.termType) {
        case ast::TermType::VARIABLE: {
            auto ref = lookup(static_cast<const ast::Variable&>(term).name);
            return ref ? readVariable(*ref, tuple, l) : unboundTerm(l);
        }
        case ast::TermType::IRI:
        case ast::TermType::PREFIXED_NAME: {
            mlir::Value iri = builder.create<db::ConstantOp>(l, db::StringType::get(builder.getContext()), builder.getStringAttr(terms.resolveIri(term)));
            return builder.create<variant::CreateScalarOp>(l, variantType, iri, builder.getI32IntegerAttr(xsd::to_int32(xsd::Type::AnyIRI)));
        }
        case ast::TermType::LITERAL:
            return translateLiteral(static_cast<const ast::Literal&>(term));
        case ast::TermType::BLANK_NODE:
            break;
    }
    throw SparqlUnsupportedError("blank nodes are not supported in expressions", term.loc);
}

mlir::Value ExpressionTranslator::translateLiteral(const ast::Literal& literal) {
    auto l = loc(literal);
    auto* ctxt = builder.getContext();
    auto variantType = variant::VariantType::get(ctxt);
    const std::string& lexical = literal.lexicalForm;
    xsd::Type type = xsd::Type::Unspecified;
    std::string datatypeIri;
    switch (literal.literalType) {
        case ast::LiteralType::STRING: type = xsd::Type::String; break;
        case ast::LiteralType::INTEGER: type = xsd::Type::Integer; break;
        case ast::LiteralType::DECIMAL: type = xsd::Type::Decimal; break;
        case ast::LiteralType::DOUBLE: type = xsd::Type::Double; break;
        case ast::LiteralType::BOOLEAN: type = xsd::Type::Boolean; break;
        case ast::LiteralType::LANG_STRING:
            throw SparqlUnsupportedError("language-tagged literals are not supported in expressions", literal.loc);
        case ast::LiteralType::TYPED:
            datatypeIri = terms.resolveIri(*literal.datatype);
            type = datatypeFromIri(datatypeIri);
            if (type == xsd::Type::AnyLiteralNode) type = xsd::Type::AnyLiteralScalar;
            break;
    }

    mlir::Value scalar;
    try {
        switch (type) {
            case xsd::Type::Boolean:
                scalar = builder.create<mlir::arith::ConstantIntOp>(l, lexical == "true" || lexical == "1" ? 1 : 0, 1);
                break;
            case xsd::Type::Byte: scalar = builder.create<mlir::arith::ConstantIntOp>(l, std::stoll(lexical), 8); break;
            case xsd::Type::Short: scalar = builder.create<mlir::arith::ConstantIntOp>(l, std::stoll(lexical), 16); break;
            case xsd::Type::Int: scalar = builder.create<mlir::arith::ConstantIntOp>(l, std::stoll(lexical), 32); break;
            case xsd::Type::Long:
            case xsd::Type::Integer:
                scalar = builder.create<mlir::arith::ConstantIntOp>(l, std::stoll(lexical), 64);
                break;
            case xsd::Type::Float:
                scalar = builder.create<mlir::arith::ConstantOp>(l, builder.getF32Type(), builder.getF32FloatAttr(std::stof(lexical)));
                break;
            case xsd::Type::Double:
            case xsd::Type::Decimal:
                scalar = builder.create<mlir::arith::ConstantOp>(l, builder.getF64Type(), builder.getF64FloatAttr(std::stod(lexical)));
                break;
            case xsd::Type::String:
                scalar = builder.create<db::ConstantOp>(l, db::StringType::get(ctxt), builder.getStringAttr(lexical));
                break;
            case xsd::Type::DateTime: {
                int64_t packed = gengodb::semantics::RdfDatatypeFixedHelper::packDateTime(rdf4cpp::datatypes::xsd::DateTime::from_string(lexical));
                scalar = builder.create<mlir::arith::ConstantIntOp>(l, packed, 64);
                return builder.create<variant::CreateScalarOp>(l, variantType, scalar, builder.getI32IntegerAttr(xsd::to_int32(type)));
            }
            case xsd::Type::AnyLiteralScalar: {
                std::string encoded;
                auto datatypeLength = static_cast<uint32_t>(datatypeIri.size());
                encoded.append(reinterpret_cast<const char*>(&datatypeLength), sizeof(datatypeLength));
                encoded.append(datatypeIri);
                encoded.append(lexical);
                scalar = builder.create<util::CreateConstVarLen>(l, util::VarLen32Type::get(ctxt), builder.getStringAttr(encoded));
                return builder.create<variant::CreateScalarOp>(l, variantType, scalar, builder.getI32IntegerAttr(xsd::to_int32(type)));
            }
            default:
                throw SparqlUnsupportedError("literal datatype '" + xsd::to_string(type) + "' is not supported", literal.loc);
        }
    } catch (const std::logic_error&) {
        throw SparqlSemanticError("invalid lexical form '" + lexical + "' for datatype " + xsd::to_string(type), literal.loc);
    }
    return builder.create<variant::CreateScalarOp>(l, variantType, scalar);
}

mlir::Value ExpressionTranslator::translateCast(const ast::FunctionExpression& call, mlir::Value tuple) {
    auto l = loc(call);
    auto variantType = variant::VariantType::get(builder.getContext());
    if (call.arguments.size() != 1) {
        std::string name = call.isBuiltin() ? call.builtinName + "()" : "cast";
        throw SparqlSemanticError(name + " requires exactly one argument", call.loc);
    }
    if (call.isBuiltin()) { // STR / LANG
        mlir::Value operand = translateValue(*call.arguments.front(), tuple);
        auto castOp = builder.create<variant::StrCastOp>(l, variantType, operand);
        if (call.builtinName == "LANG") castOp->setAttr("isLangCast", builder.getUnitAttr());
        return castOp;
    }
    std::string iri = terms.resolveIri(*call.iri);
    xsd::Type target = datatypeFromIri(iri);
    if (target == xsd::Type::AnyLiteralNode) throw SparqlUnsupportedError("unsupported function or cast target <" + iri + ">", call.loc);
    target = foldCastTargetType(target);
    if (!isSupportedCastTarget(target))
        throw SparqlUnsupportedError("unsupported xsd cast target '" + xsd::to_string(target) + "'", call.loc);
    mlir::Value operand = translateValue(*call.arguments.front(), tuple);
    mlir::Value typeId = builder.create<mlir::arith::ConstantIntOp>(l, xsd::to_int32(target), 32);
    return builder.create<variant::CastOp>(l, variantType, operand, typeId);
}

mlir::Value ExpressionTranslator::translateBuiltinPredicate(const ast::FunctionExpression& call, mlir::Value tuple) {
    auto l = loc(call);
    auto resultType = db::NullableType::get(builder.getContext(), builder.getI1Type());
    const auto& args = call.arguments;
    if (call.builtinName == "BOUND") {
        const auto* term = args.size() == 1 ? termOf(*args.front()) : nullptr;
        if (!term || term->termType != ast::TermType::VARIABLE) throw SparqlSemanticError("BOUND() requires exactly one variable argument, e.g. BOUND(?x)", call.loc);
        mlir::Value value = translateValue(*args.front(), tuple);
        return builder.create<variant::PredicateOp>(l, resultType, value, mlir::ValueRange{}, builder.getArrayAttr({builder.getStringAttr("BOUND")}));
    }
    if (call.builtinName == "LANGMATCHES") {
        const auto* range = args.size() == 2 ? termOf(*args[1]) : nullptr;
        if (!range || range->termType != ast::TermType::LITERAL || static_cast<const ast::Literal*>(range)->literalType != ast::LiteralType::STRING)
            throw SparqlSemanticError("LANGMATCHES() requires two arguments, the second one being a string indicating the language tag, e.g. LANGMATCHES(LANG(?x), \"de\")", call.loc);
        mlir::Value value = translateValue(*args[0], tuple);
        auto predicate = builder.getArrayAttr({builder.getStringAttr("LANGMATCHES"), builder.getStringAttr(static_cast<const ast::Literal*>(range)->lexicalForm)});
        return builder.create<variant::PredicateOp>(l, resultType, value, mlir::ValueRange{}, predicate);
    }
    if (call.builtinName == "STRSTARTS") {
        if (args.size() != 2) throw SparqlSemanticError("STRSTARTS() requires exactly two arguments", call.loc);
        mlir::Value str = translateValue(*args[0], tuple);
        mlir::Value prefix = translateValue(*args[1], tuple);
        return builder.create<variant::PredicateOp>(l, resultType, str, mlir::ValueRange{prefix}, builder.getArrayAttr({builder.getStringAttr("STRSTARTS")}));
    }
    throw SparqlUnsupportedError("unsupported FILTER function " + call.builtinName + "()", call.loc);
}

mlir::Value ExpressionTranslator::readVariable(tuples::ColumnRefAttr ref, mlir::Value tuple, mlir::Location l) {
    auto variantType = variant::VariantType::get(builder.getContext());
    mlir::Value value = builder.create<tuples::GetColumnOp>(l, ref.getColumn().type, ref, tuple);
    if (auto nullable = mlir::dyn_cast<db::NullableType>(value.getType()); nullable && mlir::isa<variant::VariantType>(nullable.getType())) {
        mlir::Value isNull = builder.create<db::IsNullOp>(l, value);
        mlir::Value raw = builder.create<db::NullableGetVal>(l, value);
        return builder.create<variant::UnspecifiedIfOp>(l, variantType, isNull, raw);
    }
    if (mlir::isa<variant::VariantType>(value.getType())) return value;
    return builder.create<gpm::GetBindingOp>(l, variantType, value);
}

mlir::Value ExpressionTranslator::unboundTerm(mlir::Location l) {
    auto variantType = variant::VariantType::get(builder.getContext());
    mlir::Value placeholder = builder.create<variant::CreateScalarOp>(l, variantType, builder.create<mlir::arith::ConstantIntOp>(l, 0, 64));
    mlir::Value always = builder.create<mlir::arith::ConstantIntOp>(l, 1, 1);
    return builder.create<variant::UnspecifiedIfOp>(l, variantType, always, placeholder);
}

} // namespace gengodb::sparql
