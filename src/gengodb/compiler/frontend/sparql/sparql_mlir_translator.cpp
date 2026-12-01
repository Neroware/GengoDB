#include "gengodb/compiler/frontend/sparql/sparql_mlir_translator.h"

#include "gengodb/compiler/frontend/sparql/driver.h"
#include "gengodb/compiler/frontend/sparql/frontend_error.h"
#include "gengodb/compiler/frontend/sparql/sparql_analyzer.h"

#include "lingodb/compiler/Dialect/DB/IR/DBDialect.h"
#include "lingodb/compiler/Dialect/DB/IR/DBOps.h"
#include "lingodb/compiler/Dialect/RelAlg/IR/RelAlgDialect.h"
#include "lingodb/compiler/Dialect/RelAlg/IR/RelAlgOps.h"
#include "lingodb/compiler/Dialect/SubOperator/MemberManager.h"
#include "lingodb/compiler/Dialect/SubOperator/SubOperatorDialect.h"
#include "lingodb/compiler/Dialect/SubOperator/SubOperatorOps.h"
#include "lingodb/compiler/Dialect/TupleStream/TupleStreamDialect.h"
#include "lingodb/compiler/Dialect/TupleStream/TupleStreamOps.h"
#include "lingodb/compiler/Dialect/util/UtilDialect.h"
#include "lingodb/compiler/Dialect/util/UtilOps.h"

#include "gengodb/compiler/Dialect/GPM/IR/GPMDialect.h"
#include "gengodb/compiler/Dialect/GPM/IR/GPMOps.h"
#include "gengodb/compiler/Dialect/GPM/IR/GPMOpsAttributes.h"
#include "gengodb/compiler/Dialect/GPM/IR/GPMOpsTypes.h"
#include "gengodb/compiler/Dialect/GraphSubOp/GraphSubOpDialect.h"
#include "gengodb/compiler/Dialect/Variant/VariantDialect.h"
#include "gengodb/compiler/Dialect/Variant/VariantOps.h"
#include "gengodb/semantics/Datatypes.h"
#include "gengodb/semantics/RdfGraph.h"

#include <rdf4cpp/datatypes/xsd/time/DateTime.hpp>

#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/Func/IR/FuncOps.h"
#include "mlir/Dialect/LLVMIR/LLVMDialect.h"
#include "mlir/Dialect/MemRef/IR/MemRef.h"
#include "mlir/Dialect/SCF/IR/SCF.h"
#include "mlir/IR/Builders.h"
#include "mlir/IR/BuiltinDialect.h"
#include "mlir/IR/BuiltinOps.h"
#include "mlir/IR/Verifier.h"

#include <map>
#include <set>

namespace gengodb::sparql {

// file://resources/ttl/coffee/coffee.ttl#rdf -> "coffee" (MLIR-identifier-safe alias of a graph IRI)
std::string uriAlias(const std::string& uri) {
    std::string name = uri;
    if (auto hash = name.rfind('#'); hash != std::string::npos) name = name.substr(0, hash);
    if (auto slash = name.rfind('/'); slash != std::string::npos) name = name.substr(slash + 1);
    if (auto dot = name.rfind('.'); dot != std::string::npos) name = name.substr(0, dot);
    if (name.empty()) name = "graph";
    std::string r;
    for (char c : name) r += (std::isalnum(static_cast<unsigned char>(c)) || c == '_') ? c : '_';
    if (r.empty() || std::isdigit(static_cast<unsigned char>(r[0]))) r = "g_" + r;
    return r;
}

namespace {
using namespace lingodb::compiler::dialect;
using namespace gengodb::compiler::dialect;
using namespace algebra;

class Translator {
    public:
    explicit Translator(mlir::MLIRContext* ctxt, mlir::OpBuilder& builder)
        : ctxt(ctxt), builder(builder),
            colMgr(ctxt->getLoadedDialect<tuples::TupleStreamDialect>()->getColumnManager()),
            memMgr(ctxt->getLoadedDialect<subop::SubOperatorDialect>()->getMemberManager()) {}

    void translate(const Node& root) {
        if (root.type != AlgebraType::PROJECT) throw std::logic_error("the root of a query must be a projection");
        const auto& project = static_cast<const ProjectNode&>(root);
        auto loc = builder.getUnknownLoc();
        auto* queryBlock = new mlir::Block;
        mlir::Type tableType;
        {
            mlir::OpBuilder::InsertionGuard guard(builder);
            builder.setInsertionPointToStart(queryBlock);
            mlir::Value stream = emit(*project.input);
            llvm::SmallVector<subop::Member> members;
            llvm::SmallVector<mlir::Attribute> colRefs, colNames;
            for (size_t i = 0; i < project.projection.size(); i++) {
                const auto& name = project.projection[i];
                members.push_back(memMgr.createMember("col" + std::to_string(i + 1), db::StringType::get(ctxt)));
                colRefs.push_back(ref(*project.vars.lookup(name)));
                colNames.push_back(mlir::StringAttr::get(ctxt, name));
            }
            tableType = subop::LocalTableType::get(ctxt, subop::StateMembersAttr::get(ctxt, members), mlir::ArrayAttr::get(ctxt, colNames));
            auto mat = builder.create<relalg::MaterializeOp>(loc, tableType, stream, mlir::ArrayAttr::get(ctxt, colRefs), mlir::ArrayAttr::get(ctxt, colNames));
            builder.create<relalg::QueryReturnOp>(loc, mlir::ValueRange{mat.getResult()});
        }
        auto queryOp = builder.create<relalg::QueryOp>(loc, mlir::TypeRange{tableType}, mlir::ValueRange{});
        queryOp.getRegion().push_back(queryBlock);
        builder.create<subop::SetResultOp>(loc, 0, queryOp.getResults().front());
    }

    private:
    mlir::MLIRContext* ctxt;
    mlir::OpBuilder& builder;
    tuples::ColumnManager& colMgr;
    subop::MemberManager& memMgr;
    // aggregate key -> result column of the enclosing GROUP
    std::map<std::string, VarRef> aggCols;

    //===------------------------------ columns ------------------------------===//

    mlir::Type typeOf(VarType type) {
        switch (type) {
            case VarType::BINDING: return gpm::VariableBindingType::get(ctxt);
            case VarType::NULLABLE_BINDING: return db::NullableType::get(ctxt, gpm::VariableBindingType::get(ctxt));
            case VarType::COMPUTED: return db::NullableType::get(ctxt, variant::VariantType::get(ctxt));
            case VarType::VALUE: return variant::VariantType::get(ctxt);
        }
        throw std::logic_error("invalid VarType");
    }
    tuples::ColumnDefAttr def(const VarRef& var, mlir::Attribute fromExisting = {}) {
        auto attr = colMgr.createDef(var.scope, var.name, fromExisting);
        attr.getColumn().type = typeOf(var.type);
        return attr;
    }
    tuples::ColumnRefAttr ref(const VarRef& var) {
        return colMgr.createRef(var.scope, var.name);
    }

    //===------------------------------ patterns ------------------------------===//

    mlir::Value emit(const Node& node) {
        switch (node.type) {
            case AlgebraType::BGP: return emitBgp(static_cast<const BgpNode&>(node));
            case AlgebraType::JOIN:
            case AlgebraType::LEFT_JOIN:
            case AlgebraType::UNION:
            case AlgebraType::MINUS: return emitBinary(static_cast<const BinaryNode&>(node));
            case AlgebraType::FILTER: return emitFilter(static_cast<const FilterNode&>(node));
            case AlgebraType::EXTEND: return emitExtend(static_cast<const ExtendNode&>(node));
            case AlgebraType::UNIT: return createUnitRelation();
            case AlgebraType::GROUP: return emitGroup(static_cast<const GroupNode&>(node));
            case AlgebraType::ORDER_BY: return emitOrderBy(static_cast<const OrderByNode&>(node));
            case AlgebraType::DISTINCT: return emitDistinct(static_cast<const DistinctNode&>(node));
            case AlgebraType::SLICE: return emitSlice(static_cast<const SliceNode&>(node));
            case AlgebraType::PROJECT: throw std::logic_error("nested projection");
        }
        throw std::logic_error("invalid AlgebraType");
    }

    mlir::Attribute termAttr(const Slot& slot) {
        switch (slot.kind) {
            case Slot::Kind::IRI: return gpm::IdentifierTermAttr::get(ctxt, mlir::StringAttr::get(ctxt, slot.value));
            case Slot::Kind::BLANK_NODE: return gpm::BNodeTermAttr::get(ctxt, mlir::StringAttr::get(ctxt, slot.value));
            case Slot::Kind::VARIABLE:
                if (slot.isDef) return gpm::VariableTermAttr::get(ctxt, def(slot.ref));
                return gpm::VariableTermAttr::get(ctxt, ref(slot.ref));
        }
        throw std::logic_error("invalid slot");
    }

    // a BGP evaluates on its own named graph: named_graph + basic_graph_pattern { triple chain }
    mlir::Value emitBgp(const BgpNode& bgp) {
        auto loc = builder.getUnknownLoc();
        auto streamType = tuples::TupleStreamType::get(ctxt);
        std::string alias = uriAlias(bgp.graphIri);
        std::string graphScope = colMgr.getUniqueScope("graphs");
        auto graphDef = colMgr.createDef(graphScope, alias);
        graphDef.getColumn().type = gpm::GraphReferenceType::get(ctxt, mlir::StringAttr::get(ctxt, alias), mlir::StringAttr::get(ctxt, bgp.graphIri));
        mlir::Value graph = builder.create<gpm::NamedGraphOp>(loc, graphDef);
        auto graphRef = colMgr.createRef(graphScope, alias);

        auto bgpOp = builder.create<gpm::BasicGraphPatternOp>(loc, streamType, graph);
        auto* block = new mlir::Block;
        mlir::Value current = block->addArgument(streamType, loc);
        bgpOp.getPattern().push_back(block);
        mlir::OpBuilder::InsertionGuard guard(builder);
        builder.setInsertionPointToStart(block);
        for (const auto& t : bgp.triples) {
            auto s = termAttr(t.subject);
            if (t.path) {
                auto o = termAttr(t.object);
                llvm::SmallVector<mlir::Attribute> predicates;
                for (const auto& iri : t.path->iris) predicates.push_back(gpm::IdentifierTermAttr::get(ctxt, builder.getStringAttr(iri)));
                current = builder.create<gpm::PathOp>(loc, streamType, current, graphRef, s, o, builder.getArrayAttr(predicates), builder.getI64IntegerAttr(t.path->minLength));
            } else {
                auto p = termAttr(t.predicate);
                auto o = termAttr(t.object);
                current = builder.create<gpm::TriplePatternOp>(loc, streamType, current, graphRef, s, p, o, tuples::ColumnDefAttr());
            }
        }
        builder.create<tuples::ReturnOp>(loc, current);
        return bgpOp.getRes();
    }

    mlir::Value emitBinary(const BinaryNode& node) {
        auto loc = builder.getUnknownLoc();
        if (node.type == AlgebraType::MINUS) throw SparqlUnsupportedError("MINUS is not yet supported", node.loc);
        mlir::Value left = emit(*node.left);
        mlir::Value right = emit(*node.right);
        llvm::SmallVector<mlir::Attribute> mapping;
        for (const auto& entry : node.mapping) {
            auto side = [&](const std::optional<VarRef>& var) -> mlir::Attribute {
                if (var) return ref(*var);
                return mlir::UnitAttr::get(ctxt);
            };
            mapping.push_back(def(entry.out, builder.getArrayAttr({side(entry.left), side(entry.right)})));
        }
        auto streamType = tuples::TupleStreamType::get(ctxt);
        auto mappingAttr = builder.getArrayAttr(mapping);
        switch (node.type) {
            case AlgebraType::JOIN: return builder.create<gpm::JoinOp>(loc, streamType, left, right, mappingAttr);
            case AlgebraType::UNION: return builder.create<gpm::BagOp>(loc, streamType, left, right, mappingAttr);
            case AlgebraType::LEFT_JOIN: {
                auto op = builder.create<gpm::LeftJoinOp>(loc, streamType, left, right, mappingAttr);
                if (node.expr) {
                auto* block = new mlir::Block;
                auto tupleArg = block->addArgument(tuples::TupleType::get(ctxt), loc);
                op.getPredicate().push_back(block);
                mlir::OpBuilder::InsertionGuard guard(builder);
                builder.setInsertionPointToStart(block);
                builder.create<tuples::ReturnOp>(loc, translateFilterExpr(*node.expr, tupleArg));
                }
                return op.getRes();
            }
            default: throw std::logic_error("invalid binary node");
        }
    }

    mlir::Value conjunction(const std::vector<ExprPtr>& exprs, mlir::Value tupleArg) {
        llvm::SmallVector<mlir::Value> preds;
        for (const auto& e : exprs) preds.push_back(translateFilterExpr(*e, tupleArg));
        if (preds.size() == 1) return preds.front();
        return builder.create<db::AndOp>(builder.getUnknownLoc(), preds);
    }

    mlir::Value emitFilter(const FilterNode& node) {
        auto loc = builder.getUnknownLoc();
        mlir::Value input = emit(*node.input);
        auto* block = new mlir::Block;
        auto tupleArg = block->addArgument(tuples::TupleType::get(ctxt), loc);
        mlir::Value result;
        if (node.having) {
            auto op = builder.create<relalg::SelectionOp>(loc, tuples::TupleStreamType::get(ctxt), input);
            op.getPredicate().push_back(block);
            result = op.getResult();
        } else {
            auto op = builder.create<gpm::FilterOp>(loc, tuples::TupleStreamType::get(ctxt), input);
            op.getPredicate().push_back(block);
            result = op.getRes();
        }
        mlir::OpBuilder::InsertionGuard guard(builder);
        builder.setInsertionPointToStart(block);
        builder.create<tuples::ReturnOp>(loc, conjunction(node.exprs, tupleArg));
        return result;
    }

    mlir::Value emitExtend(const ExtendNode& node) {
        auto loc = builder.getUnknownLoc();
        mlir::Value input = emit(*node.input);
        auto* block = new mlir::Block;
        auto tupleArg = block->addArgument(tuples::TupleType::get(ctxt), loc);
        mlir::Value value;
        {
            mlir::OpBuilder::InsertionGuard guard(builder);
            builder.setInsertionPointToStart(block);
            value = translateArithExpr(*node.expr, tupleArg);
            // a BIND produces an unbound (null) value for an error / unbound result
            if (!node.selectExpression) value = termOrNull(value);
            builder.create<tuples::ReturnOp>(loc, value);
        }
        if (node.selectExpression) {
            auto outDef = colMgr.createDef(node.out.scope, node.out.name);
            outDef.getColumn().type = value.getType();
            auto mapOp = builder.create<relalg::MapOp>(loc, tuples::TupleStreamType::get(ctxt), input, builder.getArrayAttr({outDef}));
            mapOp.getPredicate().push_back(block);
            return mapOp.getResult();
        }
        auto extendOp = builder.create<gpm::ExtendOp>(loc, tuples::TupleStreamType::get(ctxt), input, def(node.out));
        extendOp.getExpression().push_back(block);
        return extendOp.getRes();
    }

    mlir::Value createUnitRelation() {
        auto loc = builder.getUnknownLoc();
        auto unitDef = colMgr.createDef(colMgr.getUniqueScope("unit"), "unit");
        unitDef.getColumn().type = builder.getI32Type();
        auto row = builder.getArrayAttr({builder.getI32IntegerAttr(0)});
        return builder.create<relalg::ConstRelationOp>(loc, builder.getArrayAttr({unitDef}), builder.getArrayAttr({row}));
    }

    //===------------------------------ solution modifiers ------------------------------===//

    mlir::Value buildExprMap(mlir::Value stream, const std::vector<std::tuple<const Expr*, bool, VarRef>>& exprs, std::vector<tuples::ColumnDefAttr>& outDefs) {
        auto loc = builder.getUnknownLoc();
        auto* block = new mlir::Block;
        auto tupleArg = block->addArgument(tuples::TupleType::get(ctxt), loc);
        llvm::SmallVector<mlir::Attribute> cols;
        {
            mlir::OpBuilder::InsertionGuard guard(builder);
            builder.setInsertionPointToStart(block);
            llvm::SmallVector<mlir::Value> vals;
            for (const auto& [expr, nullable, var] : exprs) {
                mlir::Value v = translateArithExpr(*expr, tupleArg);
                if (nullable) v = termOrNull(v);
                auto colDef = colMgr.createDef(var.scope, var.name);
                colDef.getColumn().type = v.getType();
                cols.push_back(colDef);
                outDefs.push_back(colDef);
                vals.push_back(v);
            }
            builder.create<tuples::ReturnOp>(loc, vals);
        }
        auto mapOp = builder.create<relalg::MapOp>(loc, tuples::TupleStreamType::get(ctxt), stream, builder.getArrayAttr(cols));
        mapOp.getPredicate().push_back(block);
        return mapOp.getResult();
    }

    mlir::Value emitGroup(const GroupNode& group) {
        auto loc = builder.getUnknownLoc();
        auto variantType = variant::VariantType::get(ctxt);
        auto nullableVariantType = db::NullableType::get(ctxt, variantType);
        auto i64Type = builder.getI64Type();
        const auto& scope = group.scope;
        mlir::Value input = emit(*group.input);

        // pre-computation: key expressions (as nullable terms) and non-variable aggregate arguments
        auto poisonsOnError = [](AggFn fn) { return fn == AggFn::SUM || fn == AggFn::AVG; };
        std::vector<std::tuple<const Expr*, bool, VarRef>> preExprs;
        std::map<std::string, VarRef> preCols; // exprKey|mode -> column
        for (const auto& key : group.keys) {
            if (key.expr) preExprs.emplace_back(key.expr.get(), true, key.out);
        }
        for (const auto& agg : group.aggregates) {
            if (!agg->arg || agg->arg->type == ExprType::VARIABLE) continue;
            bool nullable = !poisonsOnError(agg->fn);
            auto k = exprKey(*agg->arg) + (nullable ? "|null" : "|keep");
            if (preCols.contains(k)) continue;
            VarRef col{scope, "pre" + std::to_string(preCols.size())};
            preCols[k] = col;
            preExprs.emplace_back(agg->arg.get(), nullable, col);
        }
        std::vector<tuples::ColumnDefAttr> preDefs;
        if (!preExprs.empty()) input = buildExprMap(input, preExprs, preDefs);

        auto argRefOf = [&](const AggregateExpr& a) -> tuples::ColumnRefAttr {
            if (a.arg->type == ExprType::VARIABLE) return ref(*static_cast<const VariableExpr&>(*a.arg).ref);
            return ref(preCols.at(exprKey(*a.arg) + (!poisonsOnError(a.fn) ? "|null" : "|keep")));
        };

        llvm::SmallVector<mlir::Attribute> groupRefs;
        for (const auto& key : group.keys) groupRefs.push_back(ref(key.out));

        auto* block = new mlir::Block;
        mlir::Value streamArg = block->addArgument(tuples::TupleStreamType::get(ctxt), loc);
        block->addArgument(tuples::TupleType::get(ctxt), loc);
        llvm::SmallVector<mlir::Attribute> computedCols;
        std::vector<tuples::ColumnDefAttr> resultDefs;
        std::map<size_t, tuples::ColumnDefAttr> avgCountDefs;
        {
            mlir::OpBuilder::InsertionGuard guard(builder);
            builder.setInsertionPointToStart(block);
            std::map<std::string, mlir::Value> distinctStreams;
            llvm::SmallVector<mlir::Value> results;
            for (size_t i = 0; i < group.aggregates.size(); i++) {
                const auto& a = *group.aggregates[i];
                tuples::ColumnRefAttr argRef;
                if (a.arg) argRef = argRefOf(a);
                mlir::Value rel = streamArg;
                if (a.distinct) {
                std::string distinctKey = a.arg ? std::to_string(reinterpret_cast<uintptr_t>(&argRef.getColumn())) : "*";
                auto it = distinctStreams.find(distinctKey);
                if (it != distinctStreams.end()) {
                    rel = it->second;
                } else {
                    llvm::SmallVector<mlir::Attribute> cols;
                    if (!a.arg) {
                        for (const auto& [name, var] : group.input->vars.entries()) cols.push_back(ref(var));
                    } else {
                        cols.push_back(argRef);
                    }
                    rel = builder.create<relalg::ProjectionOp>(loc, relalg::SetSemantic::distinct, streamArg, builder.getArrayAttr(cols));
                    distinctStreams[distinctKey] = rel;
                }
                }
                mlir::Value res;
                switch (a.fn) {
                case AggFn::COUNT:
                    if (!a.arg)
                        res = builder.create<relalg::CountRowsOp>(loc, i64Type, rel);
                    else
                        res = builder.create<relalg::AggrFuncOp>(loc, i64Type, relalg::AggrFunc::count, rel, argRef);
                    break;
                case AggFn::SUM:
                    res = builder.create<relalg::AggrFuncOp>(loc, variantType, relalg::AggrFunc::sum, rel, argRef);
                    break;
                case AggFn::AVG: {
                    res = builder.create<relalg::AggrFuncOp>(loc, variantType, relalg::AggrFunc::sum, rel, argRef);
                    mlir::Value cnt = builder.create<relalg::AggrFuncOp>(loc, i64Type, relalg::AggrFunc::count, rel, argRef);
                    auto cntDef = colMgr.createDef(scope, "agg" + std::to_string(i) + "_count");
                    cntDef.getColumn().type = i64Type;
                    computedCols.push_back(cntDef);
                    results.push_back(cnt);
                    avgCountDefs[i] = cntDef;
                    break;
                }
                case AggFn::MIN:
                    res = builder.create<relalg::AggrFuncOp>(loc, nullableVariantType, relalg::AggrFunc::min, rel, argRef);
                    break;
                case AggFn::MAX:
                    res = builder.create<relalg::AggrFuncOp>(loc, nullableVariantType, relalg::AggrFunc::max, rel, argRef);
                    break;
                case AggFn::SAMPLE:
                    res = builder.create<relalg::AggrFuncOp>(loc, nullableVariantType, relalg::AggrFunc::any, rel, argRef);
                    break;
                case AggFn::GROUP_CONCAT: {
                    auto op = builder.create<relalg::AggrFuncOp>(loc, nullableVariantType, relalg::AggrFunc::group_concat, rel, argRef);
                    op->setAttr("separator", builder.getStringAttr(a.separator));
                    res = op;
                    break;
                }
                }
                auto resultDef = colMgr.createDef(scope, "agg" + std::to_string(i));
                resultDef.getColumn().type = res.getType();
                computedCols.push_back(resultDef);
                resultDefs.push_back(resultDef);
                results.push_back(res);
            }
            builder.create<tuples::ReturnOp>(loc, results);
        }
        auto aggrOp = builder.create<relalg::AggregationOp>(loc, tuples::TupleStreamType::get(ctxt), input, builder.getArrayAttr(groupRefs), builder.getArrayAttr(computedCols));
        aggrOp.getAggrFunc().push_back(block);
        mlir::Value stream = aggrOp.getResult();

        // post-processing into terms: COUNT -> integer term, AVG -> sum / count, GROUP_CONCAT -> "" for an empty group
        llvm::SmallVector<size_t> postIdx;
        for (size_t i = 0; i < group.aggregates.size(); i++) {
            auto fn = group.aggregates[i]->fn;
            if (fn == AggFn::COUNT || fn == AggFn::AVG || fn == AggFn::GROUP_CONCAT) postIdx.push_back(i);
        }
        if (!postIdx.empty()) {
            auto* mapBlock = new mlir::Block;
            auto tupleArg = mapBlock->addArgument(tuples::TupleType::get(ctxt), loc);
            llvm::SmallVector<mlir::Attribute> mapCols;
            {
                mlir::OpBuilder::InsertionGuard guard(builder);
                builder.setInsertionPointToStart(mapBlock);
                llvm::SmallVector<mlir::Value> mapped;
                for (size_t i : postIdx) {
                auto resultRef = colMgr.createRef(resultDefs[i].getColumnPtr().get());
                auto fn = group.aggregates[i]->fn;
                if (fn == AggFn::COUNT) {
                    mlir::Value cnt = builder.create<tuples::GetColumnOp>(loc, i64Type, resultRef, tupleArg);
                    mapped.push_back(builder.create<variant::CreateScalarOp>(loc, variantType, cnt));
                } else if (fn == AggFn::GROUP_CONCAT) {
                    mlir::Value cat = builder.create<tuples::GetColumnOp>(loc, nullableVariantType, resultRef, tupleArg);
                    mlir::Value isNull = builder.create<db::IsNullOp>(loc, cat);
                    mlir::Value raw = builder.create<db::NullableGetVal>(loc, cat);
                    mlir::Value emptyStr = builder.create<db::ConstantOp>(loc, db::StringType::get(ctxt), builder.getStringAttr(""));
                    mlir::Value empty = builder.create<variant::CreateScalarOp>(loc, variantType, emptyStr);
                    mapped.push_back(builder.create<mlir::arith::SelectOp>(loc, isNull, empty, raw));
                } else {
                    mlir::Value sum = builder.create<tuples::GetColumnOp>(loc, variantType, resultRef, tupleArg);
                    auto cntRef = colMgr.createRef(avgCountDefs.at(i).getColumnPtr().get());
                    mlir::Value cnt = builder.create<tuples::GetColumnOp>(loc, i64Type, cntRef, tupleArg);
                    mlir::Value zero = builder.create<mlir::arith::ConstantIntOp>(loc, 0, 64);
                    mlir::Value one = builder.create<mlir::arith::ConstantIntOp>(loc, 1, 64);
                    mlir::Value isEmpty = builder.create<mlir::arith::CmpIOp>(loc, mlir::arith::CmpIPredicate::eq, cnt, zero);
                    mlir::Value divisor = builder.create<mlir::arith::SelectOp>(loc, isEmpty, one, cnt);
                    mlir::Value divisorTerm = builder.create<variant::CreateScalarOp>(loc, variantType, divisor);
                    mapped.push_back(builder.create<variant::ArithOp>(loc, variantType, variant::VariantArithPredicate::div, sum, divisorTerm));
                }
                auto termDef = colMgr.createDef(scope, "agg" + std::to_string(i) + "_term");
                termDef.getColumn().type = variantType;
                mapCols.push_back(termDef);
                }
                builder.create<tuples::ReturnOp>(loc, mapped);
            }
            auto mapOp = builder.create<relalg::MapOp>(loc, tuples::TupleStreamType::get(ctxt), stream, builder.getArrayAttr(mapCols));
            mapOp.getPredicate().push_back(mapBlock);
            stream = mapOp.getResult();
        }
        for (size_t i = 0; i < group.aggregates.size(); i++) aggCols[group.aggregates[i]->key()] = group.aggregateRefs[i];
        return stream;
    }

    mlir::Value emitOrderBy(const OrderByNode& node) {
        auto loc = builder.getUnknownLoc();
        mlir::Value stream = emit(*node.input);
        llvm::SmallVector<tuples::ColumnRefAttr> keyRefs(node.keys.size());
        std::vector<std::tuple<const Expr*, bool, VarRef>> computed;
        std::vector<size_t> computedIdx;
        for (size_t i = 0; i < node.keys.size(); i++) {
            const auto& expr = *node.keys[i].expr;
            if (expr.type == ExprType::VARIABLE) {
                keyRefs[i] = ref(*static_cast<const VariableExpr&>(expr).ref);
            } else {
                computed.emplace_back(&expr, false, VarRef{colMgr.getUniqueScope("orderby"), "key" + std::to_string(i)});
                computedIdx.push_back(i);
            }
        }
        if (!computed.empty()) {
            std::vector<tuples::ColumnDefAttr> defs;
            stream = buildExprMap(stream, computed, defs);
            for (size_t j = 0; j < computedIdx.size(); j++) keyRefs[computedIdx[j]] = colMgr.createRef(defs[j].getColumnPtr().get());
        }
        llvm::SmallVector<mlir::Attribute> sortSpecs;
        for (size_t i = 0; i < node.keys.size(); i++) {
            sortSpecs.push_back(relalg::SortSpecificationAttr::get(ctxt, keyRefs[i], node.keys[i].descending ? relalg::SortSpec::desc : relalg::SortSpec::asc));
        }
        return builder.create<relalg::SortOp>(loc, tuples::TupleStreamType::get(ctxt), stream, builder.getArrayAttr(sortSpecs));
    }

    mlir::Value emitDistinct(const DistinctNode& node) {
        mlir::Value stream = emit(*node.input);
        llvm::SmallVector<mlir::Attribute> cols;
        for (const auto& name : node.projection) cols.push_back(ref(*node.vars.lookup(name)));
        return builder.create<relalg::ProjectionOp>(builder.getUnknownLoc(), relalg::SetSemantic::distinct, stream, builder.getArrayAttr(cols));
    }

    mlir::Value emitSlice(const SliceNode& node) {
        auto loc = builder.getUnknownLoc();
        mlir::Value stream = emit(*node.input);
        if (node.offset) stream = builder.create<relalg::OffsetOp>(loc, tuples::TupleStreamType::get(ctxt), static_cast<int32_t>(*node.offset), stream);
        if (node.limit) stream = builder.create<relalg::LimitOp>(loc, tuples::TupleStreamType::get(ctxt), static_cast<int32_t>(*node.limit), stream);
        return stream;
    }

    //===------------------------------ expressions ------------------------------===//

    static variant::VariantCmpPredicate toVariantCmpPredicate(CompareOp op) {
        switch (op) {
            case CompareOp::EQ: return variant::VariantCmpPredicate::eq;
            case CompareOp::NEQ: return variant::VariantCmpPredicate::neq;
            case CompareOp::LT: return variant::VariantCmpPredicate::lt;
            case CompareOp::LTE: return variant::VariantCmpPredicate::lte;
            case CompareOp::GT: return variant::VariantCmpPredicate::gt;
            case CompareOp::GTE: return variant::VariantCmpPredicate::gte;
        }
        throw std::logic_error("invalid compare operator");
    }
    static variant::VariantArithPredicate toVariantArithPredicate(ArithOp op) {
        switch (op) {
            case ArithOp::ADD: return variant::VariantArithPredicate::add;
            case ArithOp::SUB: return variant::VariantArithPredicate::sub;
            case ArithOp::MUL: return variant::VariantArithPredicate::mul;
            case ArithOp::DIV: return variant::VariantArithPredicate::div;
        }
        throw std::logic_error("invalid arithmetic operator");
    }

    mlir::Value readTerm(tuples::ColumnRefAttr colRef, mlir::Value tupleArg) {
        auto loc = builder.getUnknownLoc();
        auto variantType = variant::VariantType::get(ctxt);
        mlir::Value val = builder.create<tuples::GetColumnOp>(loc, colRef.getColumn().type, colRef, tupleArg);
        if (auto nullable = mlir::dyn_cast<db::NullableType>(val.getType()); nullable && mlir::isa<variant::VariantType>(nullable.getType())) {
            mlir::Value isNull = builder.create<db::IsNullOp>(loc, val);
            mlir::Value raw = builder.create<db::NullableGetVal>(loc, val);
            return builder.create<variant::UnspecifiedIfOp>(loc, variantType, isNull, raw);
        }
        if (mlir::isa<variant::VariantType>(val.getType())) return val;
        return builder.create<gpm::GetBindingOp>(loc, variantType, val);
    }
    mlir::Value termOrNull(mlir::Value v) {
        auto loc = builder.getUnknownLoc();
        auto nullableVariantType = db::NullableType::get(ctxt, variant::VariantType::get(ctxt));
        mlir::Value unspecTag = builder.create<mlir::arith::ConstantIntOp>(loc, semantics::xsd::to_int32(semantics::xsd::Type::Unspecified), 32);
        mlir::Value isUnspec = builder.create<variant::VariantIsAOp>(loc, builder.getI1Type(), v, unspecTag);
        return builder.create<db::AsNullableOp>(loc, nullableVariantType, v, isUnspec);
    }
    mlir::Value unboundTerm() {
        auto loc = builder.getUnknownLoc();
        mlir::Value placeholder = builder.create<variant::CreateScalarOp>(loc, variant::VariantType::get(ctxt), builder.create<mlir::arith::ConstantIntOp>(loc, 0, 64));
        mlir::Value always = builder.create<mlir::arith::ConstantIntOp>(loc, 1, 1);
        return builder.create<variant::UnspecifiedIfOp>(loc, variant::VariantType::get(ctxt), always, placeholder);
    }
    mlir::Value literalScalar(const LiteralExpr& lit, mlir::Location loc) {
        using semantics::xsd::Type;
        switch (lit.xsdType) {
            case Type::Boolean: return builder.create<mlir::arith::ConstantIntOp>(loc, lit.lexicalForm == "true" ? 1 : 0, 1);
            case Type::Byte: return builder.create<mlir::arith::ConstantIntOp>(loc, std::stoll(lit.lexicalForm), 8);
            case Type::Short: return builder.create<mlir::arith::ConstantIntOp>(loc, std::stoll(lit.lexicalForm), 16);
            case Type::Int: return builder.create<mlir::arith::ConstantIntOp>(loc, std::stoll(lit.lexicalForm), 32);
            case Type::Long:
            case Type::Integer: return builder.create<mlir::arith::ConstantIntOp>(loc, std::stoll(lit.lexicalForm), 64);
            case Type::Float: return builder.create<mlir::arith::ConstantOp>(loc, builder.getF32Type(), builder.getFloatAttr(builder.getF32Type(), std::stof(lit.lexicalForm)));
            case Type::Double:
            case Type::Decimal: return builder.create<mlir::arith::ConstantOp>(loc, builder.getF64Type(), builder.getFloatAttr(builder.getF64Type(), std::stod(lit.lexicalForm)));
            case Type::String:
            case Type::AnyIRI: return builder.create<db::ConstantOp>(loc, db::StringType::get(ctxt), builder.getStringAttr(lit.lexicalForm));
            case Type::AnyLiteralScalar: {
                std::string encoded;
                uint32_t dtLen = static_cast<uint32_t>(lit.datatypeIri.size());
                encoded.append(reinterpret_cast<const char*>(&dtLen), sizeof(dtLen));
                encoded.append(lit.datatypeIri);
                encoded.append(lit.lexicalForm);
                return builder.create<util::CreateConstVarLen>(loc, util::VarLen32Type::get(ctxt), builder.getStringAttr(encoded));
            }
            default:
                throw SparqlUnsupportedError("literal datatype '" + semantics::xsd::to_string(lit.xsdType) +
                                                "' is not supported (only boolean, integer-family, float, double, decimal, and string literals are)",
                                            lit.loc);
        }
    }

    mlir::Value translateArithExpr(const Expr& expr, mlir::Value tupleArg) {
        auto loc = builder.getUnknownLoc();
        auto variantType = variant::VariantType::get(ctxt);
        switch (expr.type) {
            case ExprType::VARIABLE: {
                const auto& var = static_cast<const VariableExpr&>(expr);
                if (!var.ref) return unboundTerm();
                return readTerm(ref(*var.ref), tupleArg);
            }
            case ExprType::LITERAL: {
                const auto& lit = static_cast<const LiteralExpr&>(expr);
                using semantics::xsd::Type;
                if (lit.xsdType == Type::DateTime) {
                auto value = rdf4cpp::datatypes::xsd::DateTime::from_string(lit.lexicalForm);
                int64_t packed = semantics::RdfDatatypeFixedHelper::packDateTime(value);
                mlir::Value scalar = builder.create<mlir::arith::ConstantIntOp>(loc, packed, 64);
                return builder.create<variant::CreateScalarOp>(loc, variantType, scalar, builder.getI32IntegerAttr(semantics::xsd::to_int32(Type::DateTime)));
                }
                mlir::Value scalar = literalScalar(lit, loc);
                if (lit.xsdType == Type::AnyIRI || lit.xsdType == Type::AnyLiteralScalar) {
                return builder.create<variant::CreateScalarOp>(loc, variantType, scalar, builder.getI32IntegerAttr(semantics::xsd::to_int32(lit.xsdType)));
                }
                return builder.create<variant::CreateScalarOp>(loc, variantType, scalar);
            }
            case ExprType::NEGATE: {
                mlir::Value operand = translateArithExpr(*static_cast<const NegateExpr&>(expr).operand, tupleArg);
                mlir::Value zeroScalar = builder.create<mlir::arith::ConstantIntOp>(loc, 0, 64);
                mlir::Value zero = builder.create<variant::CreateScalarOp>(loc, variantType, zeroScalar);
                return builder.create<variant::ArithOp>(loc, variantType, variant::VariantArithPredicate::sub, zero, operand);
            }
            case ExprType::ARITH: {
                const auto& e = static_cast<const ArithExpr&>(expr);
                mlir::Value lhs = translateArithExpr(*e.lhs, tupleArg);
                mlir::Value rhs = translateArithExpr(*e.rhs, tupleArg);
                return builder.create<variant::ArithOp>(loc, variantType, toVariantArithPredicate(e.op), lhs, rhs);
            }
            case ExprType::CAST: {
                const auto& e = static_cast<const CastExpr&>(expr);
                mlir::Value operand = translateArithExpr(*e.operand, tupleArg);
                if (e.isLangCast) {
                auto castOp = builder.create<variant::StrCastOp>(loc, variantType, operand);
                castOp->setAttr("isLangCast", builder.getUnitAttr());
                return castOp;
                }
                if (!e.targetType) return builder.create<variant::StrCastOp>(loc, variantType, operand);
                mlir::Value typeId = builder.create<mlir::arith::ConstantIntOp>(loc, semantics::xsd::to_int32(*e.targetType), 32);
                return builder.create<variant::CastOp>(loc, variantType, operand, typeId);
            }
            case ExprType::AGGREGATE: {
                const auto& e = static_cast<const AggregateExpr&>(expr);
                auto it = aggCols.find(e.key());
                if (it == aggCols.end()) throw SparqlSemanticError(std::string("Aggregate ") + aggFnName(e.fn) + "() used outside of an aggregation context", e.loc);
                return readTerm(ref(it->second), tupleArg);
            }
            default:
                throw SparqlUnsupportedError("Unsupported value expression (only variables, literals, arithmetic, casts, unary '-' and aggregates are supported here)", expr.loc);
        }
    }

    mlir::Value translatePredicateCall(const FunctionExpr& fc, mlir::Value tupleArg) {
        auto loc = builder.getUnknownLoc();
        auto resType = db::NullableType::get(ctxt, builder.getI1Type());
        if (fc.name == "BOUND") {
            if (fc.args.size() != 1 || fc.args[0]->type != ExprType::VARIABLE) throw SparqlSemanticError("BOUND() requires exactly one variable argument, e.g. BOUND(?x)", fc.loc);
            mlir::Value var = translateArithExpr(*fc.args[0], tupleArg);
            return builder.create<variant::PredicateOp>(loc, resType, var, mlir::ValueRange{}, builder.getArrayAttr({builder.getStringAttr("BOUND")}));
        }
        if (fc.name == "LANGMATCHES") {
            if (fc.args.size() != 2) throw SparqlSemanticError("LANGMATCHES() requires exactly two arguments, e.g. LANGMATCHES(?x, \"en\")", fc.loc);
            mlir::Value var = translateArithExpr(*fc.args[0], tupleArg);
            if (fc.args[1]->type != ExprType::LITERAL || static_cast<const LiteralExpr&>(*fc.args[1]).xsdType != semantics::xsd::Type::String) {
                throw SparqlSemanticError("LANGMATCHES()'s second argument must be a string literal language range", fc.loc);
            }
            const auto& range = static_cast<const LiteralExpr&>(*fc.args[1]);
            return builder.create<variant::PredicateOp>(loc, resType, var, mlir::ValueRange{}, builder.getArrayAttr({builder.getStringAttr("LANGMATCHES"), builder.getStringAttr(range.lexicalForm)}));
        }
        if (fc.name == "STRSTARTS") {
            if (fc.args.size() != 2) throw SparqlSemanticError("STRSTARTS() requires exactly two arguments, e.g. STRSTARTS(STR(?x), \"abc\")", fc.loc);
            mlir::Value str = translateArithExpr(*fc.args[0], tupleArg);
            mlir::Value prefix = translateArithExpr(*fc.args[1], tupleArg);
            return builder.create<variant::PredicateOp>(loc, resType, str, mlir::ValueRange{prefix}, builder.getArrayAttr({builder.getStringAttr("STRSTARTS")}));
        }
        throw SparqlUnsupportedError("Unsupported FILTER function '" + fc.name + "'", fc.loc);
    }

    mlir::Value translateFilterExpr(const Expr& expr, mlir::Value tupleArg) {
        auto loc = builder.getUnknownLoc();
        switch (expr.type) {
            case ExprType::NOT: return builder.create<db::NotOp>(loc, translateFilterExpr(*static_cast<const NotExpr&>(expr).operand, tupleArg));
            case ExprType::AND:
            case ExprType::OR: {
                llvm::SmallVector<mlir::Value> vals;
                for (const auto& o : static_cast<const ConjunctionExpr&>(expr).operands) vals.push_back(translateFilterExpr(*o, tupleArg));
                if (expr.type == ExprType::AND) return builder.create<db::AndOp>(loc, vals);
                return builder.create<db::OrOp>(loc, vals);
            }
            case ExprType::COMPARE: {
                const auto& e = static_cast<const CompareExpr&>(expr);
                mlir::Value lhs = translateArithExpr(*e.lhs, tupleArg);
                mlir::Value rhs = translateArithExpr(*e.rhs, tupleArg);
                return builder.create<variant::CmpOp>(loc, db::NullableType::get(ctxt, builder.getI1Type()), toVariantCmpPredicate(e.op), lhs, rhs);
            }
            case ExprType::FUNCTION: return translatePredicateCall(static_cast<const FunctionExpr&>(expr), tupleArg);
            default:
                throw SparqlUnsupportedError("Unsupported FILTER expression (only comparisons, &&, ||, !, arithmetic +-*/, and BOUND()/LANGMATCHES()/STRSTARTS() are implemented)", expr.loc);
        }
    }
};

void registerDialects(mlir::MLIRContext& context) {
   mlir::DialectRegistry registry;
   registry.insert<mlir::BuiltinDialect, relalg::RelAlgDialect, subop::SubOperatorDialect, tuples::TupleStreamDialect, db::DBDialect,
                   mlir::func::FuncDialect, mlir::arith::ArithDialect, mlir::memref::MemRefDialect, util::UtilDialect, mlir::scf::SCFDialect,
                   mlir::LLVM::LLVMDialect, gpm::GPMDialect, gsubop::GraphSubOpDialect, variant::VariantDialect>();
   context.appendDialectRegistry(registry);
   context.loadAllAvailableDialects();
}

} // namespace

std::shared_ptr<algebra::Node> buildSparqlAlgebra(const std::string& query, const std::string& defaultGraph) {
    SparqlDriver driver;
    driver.parse(query, false);
    SparqlAnalyzer analyzer(defaultGraph);
    return analyzer.analyze(driver.result);
}

mlir::ModuleOp translateSparqlAlgebra(mlir::MLIRContext& context, const algebra::Node& root) {
    mlir::OpBuilder builder(&context);
    auto loc = builder.getUnknownLoc();
    mlir::ModuleOp moduleOp = builder.create<mlir::ModuleOp>(loc);
    builder.setInsertionPointToStart(moduleOp.getBody());
    auto funcOp = builder.create<mlir::func::FuncOp>(loc, "main", builder.getFunctionType({}, {}));
    auto* body = funcOp.addEntryBlock();
    builder.setInsertionPointToStart(body);
    try {
        Translator(&context, builder).translate(root);
    } catch (...) {
        moduleOp.erase();
        throw;
    }
    builder.create<mlir::func::ReturnOp>(loc);
    if (mlir::failed(mlir::verify(moduleOp))) {
        moduleOp.erase();
        throw std::runtime_error("the generated SPARQL algebra graph failed MLIR verification");
    }
    return moduleOp;
}

void translateSparqlAlgebraToMLIR(const std::string& query, llvm::raw_ostream& out, const std::string& defaultGraph) {
    auto algebra = buildSparqlAlgebra(query, defaultGraph);
    mlir::MLIRContext context;
    registerDialects(context);
    auto moduleOp = translateSparqlAlgebra(context, *algebra);
    moduleOp->print(out);
    moduleOp.erase();
}

std::string translateSparqlAlgebraToMLIRString(const std::string& query, const std::string& defaultGraph) {
    std::string result;
    llvm::raw_string_ostream os(result);
    translateSparqlAlgebraToMLIR(query, os, defaultGraph);
    return result;
}

} // namespace gengodb::sparql
