#include "gengodb/compiler/frontend/sparql/sparql_mlir_translator.h"

#include "gengodb/compiler/Dialect/GPM/IR/GPMDialect.h"
#include "gengodb/compiler/Dialect/GPM/IR/GPMOps.h"
#include "gengodb/compiler/Dialect/GPM/IR/GPMOpsAttributes.h"
#include "gengodb/compiler/Dialect/GPM/IR/GPMOpsTypes.h"
#include "gengodb/compiler/Dialect/GraphSubOp/GraphSubOpDialect.h"
#include "gengodb/compiler/Dialect/Variant/VariantDialect.h"
#include "gengodb/compiler/frontend/sparql/driver.h"
#include "gengodb/compiler/frontend/sparql/expression_translator.h"
#include "gengodb/compiler/frontend/sparql/frontend_error.h"
#include "gengodb/compiler/frontend/sparql/sparql_analyzer.h"
#include "gengodb/compiler/frontend/sparql/sparql_canonicalizer.h"
#include "gengodb/compiler/frontend/sparql/term_resolver.h"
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

#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/Func/IR/FuncOps.h"
#include "mlir/Dialect/LLVMIR/LLVMDialect.h"
#include "mlir/Dialect/MemRef/IR/MemRef.h"
#include "mlir/Dialect/SCF/IR/SCF.h"
#include "mlir/IR/Builders.h"
#include "mlir/IR/BuiltinDialect.h"

#include <cassert>
#include <map>
#include <memory>

namespace gengodb::sparql {
namespace {
namespace db = lingodb::compiler::dialect::db;
namespace relalg = lingodb::compiler::dialect::relalg;
namespace subop = lingodb::compiler::dialect::subop;
namespace tuples = lingodb::compiler::dialect::tuples;
namespace util = lingodb::compiler::dialect::util;
namespace gpm = gengodb::compiler::dialect::gpm;
namespace gsubop = gengodb::compiler::dialect::gsubop;
namespace variant = gengodb::compiler::dialect::variant;

template <class T>
const T& as(const ast::BoundPattern& pattern) {
    assert(pattern.type == T::cType);
    return static_cast<const T&>(pattern);
}

class SparqlMLIRTranslator {
    public:
    SparqlMLIRTranslator(mlir::MLIRContext& context, mlir::OpBuilder& builder)
        : ctxt(&context), builder(builder),
            colMgr(context.getLoadedDialect<tuples::TupleStreamDialect>()->getColumnManager()),
            memMgr(context.getLoadedDialect<subop::SubOperatorDialect>()->getMemberManager()),
            terms(nullptr) {}

    void translate(const ast::BoundQuery& query) {
        auto loc = locOf(query.loc);
        auto* queryBlock = new mlir::Block;
        mlir::Type tableType;
        {
            mlir::OpBuilder::InsertionGuard guard(builder);
            builder.setInsertionPointToStart(queryBlock);

            mlir::Value rootInput;
            for (const auto& graph : query.graphs) {
                auto def = colMgr.createDef("graphs", graph->alias);
                def.getColumn().type = gpm::GraphReferenceType::get(ctxt, builder.getStringAttr(graph->alias), builder.getStringAttr(graph->iri));
                mlir::Value stream = builder.create<gpm::NamedGraphOp>(loc, def);
                if (!rootInput) rootInput = stream;
            }
            mlir::Value stream = query.where ? translateGroup(*query.where, rootInput) : rootInput;
            if (query.aggregation) stream = translateAggregation(*query.aggregation, stream);
            for (const auto& computation : query.selectExpressions) stream = computeColumns({computation}, stream, locOf(computation.value.expression->loc));

            llvm::SmallVector<mlir::Attribute> outRefs;
            for (const auto& item : query.projection) outRefs.push_back(item.variable->createRef(builder, colMgr));
            if (!query.ask) stream = applySolutionModifiers(query, stream, outRefs);

            llvm::SmallVector<mlir::Attribute> colNames;
            for (const auto& item : query.projection) colNames.push_back(builder.getStringAttr(item.name));
            if (query.describe) stream = translateDescribe(*query.describe, stream, loc, outRefs, colNames);
            if (query.ask) stream = translateAsk(query, stream, loc, outRefs, colNames);

            mlir::Type resultType = query.ask ? static_cast<mlir::Type>(builder.getI1Type()) : db::StringType::get(ctxt);
            llvm::SmallVector<subop::Member> members;
            for (size_t i = 0; i < colNames.size(); i++) members.push_back(memMgr.createMember("col" + std::to_string(i + 1), resultType));
            tableType = subop::LocalTableType::get(ctxt, subop::StateMembersAttr::get(ctxt, members), builder.getArrayAttr(colNames));
            mlir::Value table = builder.create<relalg::MaterializeOp>(loc, tableType, stream, builder.getArrayAttr(outRefs), builder.getArrayAttr(colNames));
            builder.create<relalg::QueryReturnOp>(loc, mlir::ValueRange{table});
        }
        auto queryOp = builder.create<relalg::QueryOp>(loc, mlir::TypeRange{tableType}, mlir::ValueRange{});
        queryOp.getRegion().push_back(queryBlock);
        builder.create<subop::SetResultOp>(loc, 0, queryOp.getResults().front());
    }

    private:
    mlir::Location locOf(const location& loc) {
        return mlir::FileLineColLoc::get(ctxt, "sparql", loc.begin.line, loc.begin.column);
    }
    mlir::Type streamType() { return tuples::TupleStreamType::get(ctxt); }

    //===------------------------------------------------------------------===//
    // DESCRIBE
    //===------------------------------------------------------------------===//

    mlir::Value translateDescribe(const ast::BoundDescribe& describe, mlir::Value stream, mlir::Location loc, llvm::SmallVectorImpl<mlir::Attribute>& outRefs, llvm::SmallVectorImpl<mlir::Attribute>& colNames) {
        llvm::SmallVector<mlir::Attribute> resources;
        for (const auto& iri : describe.iris) resources.push_back(gpm::IdentifierTermAttr::get(ctxt, builder.getStringAttr(iri)));
        for (auto ref : outRefs) resources.push_back(gpm::VariableTermAttr::get(ctxt, ref));
        if (!outRefs.empty()) stream = builder.create<relalg::ProjectionOp>(loc, relalg::SetSemantic::all, stream, builder.getArrayAttr(outRefs));
        stream = builder.create<gpm::CbdOp>(loc, streamType(), stream, graphRef(*describe.graph), builder.getArrayAttr(resources),
            describe.subject->createDef(builder, colMgr), describe.predicate->createDef(builder, colMgr), describe.object->createDef(builder, colMgr));
        outRefs.clear();
        colNames.clear();
        for (const auto& column : {describe.subject, describe.predicate, describe.object}) {
            outRefs.push_back(column->createRef(builder, colMgr));
            colNames.push_back(builder.getStringAttr(column->name));
        }
        return stream;
    }

    //===------------------------------------------------------------------===//
    // ASK
    //===------------------------------------------------------------------===//

    mlir::Value translateAsk(const ast::BoundQuery& query, mlir::Value stream, mlir::Location loc, llvm::SmallVectorImpl<mlir::Attribute>& outRefs, llvm::SmallVectorImpl<mlir::Attribute>& colNames) {
        auto scope = colMgr.getUniqueScope("ask");
        auto countDef = colMgr.createDef(scope, "count");
        countDef.getColumn().type = builder.getI64Type();
        auto resultDef = colMgr.createDef(scope, "boolean");
        resultDef.getColumn().type = builder.getI1Type();

        auto aggregationOp = builder.create<relalg::AggregationOp>(loc, streamType(), stream, builder.getArrayAttr({}), builder.getArrayAttr({countDef}));
        auto mapOp = builder.create<relalg::MapOp>(loc, streamType(), aggregationOp.getResult(), builder.getArrayAttr({resultDef}));
        mlir::OpBuilder::InsertionGuard guard(builder);
        {
            auto* block = new mlir::Block;
            aggregationOp.getAggrFunc().push_back(block);
            mlir::Value relation = block->addArgument(streamType(), loc);
            block->addArgument(tuples::TupleType::get(ctxt), loc);
            builder.setInsertionPointToStart(block);
            mlir::Value count = builder.create<relalg::CountRowsOp>(loc, builder.getI64Type(), relation);
            builder.create<tuples::ReturnOp>(loc, count);
        }
        {
            auto* block = new mlir::Block;
            mapOp.getPredicate().push_back(block);
            mlir::Value tuple = block->addArgument(tuples::TupleType::get(ctxt), loc);
            builder.setInsertionPointToStart(block);
            mlir::Value result;
            if (query.limit && *query.limit == 0) {
                result = builder.create<mlir::arith::ConstantIntOp>(loc, 0, 1);
            } else {
                mlir::Value count = builder.create<tuples::GetColumnOp>(loc, builder.getI64Type(), colMgr.createRef(countDef.getColumnPtr().get()), tuple);
                mlir::Value offset = builder.create<mlir::arith::ConstantIntOp>(loc, static_cast<int64_t>(query.offset.value_or(0)), 64);
                result = builder.create<mlir::arith::CmpIOp>(loc, mlir::arith::CmpIPredicate::ugt, count, offset);
            }
            builder.create<tuples::ReturnOp>(loc, result);
        }
        outRefs.assign({colMgr.createRef(resultDef.getColumnPtr().get())});
        colNames.assign({builder.getStringAttr("boolean")});
        return mapOp.getResult();
    }

    //===------------------------------------------------------------------===//
    // Solution modifiers
    //===------------------------------------------------------------------===//

    mlir::Value applySolutionModifiers(const ast::BoundQuery& query, mlir::Value stream, llvm::ArrayRef<mlir::Attribute> outRefs) {
        auto loc = locOf(query.loc);
        if (query.distinct) stream = builder.create<relalg::ProjectionOp>(loc, relalg::SetSemantic::distinct, stream, builder.getArrayAttr(outRefs));
        if (!query.orderBy.empty()) {
            stream = computeOrderKeys(query.orderBy, stream);
            llvm::SmallVector<mlir::Attribute> sortSpecs;
            for (const auto& key : query.orderBy) {
                auto spec = key.descending ? relalg::SortSpec::desc : relalg::SortSpec::asc;
                sortSpecs.push_back(relalg::SortSpecificationAttr::get(ctxt, key.column->createRef(builder, colMgr), spec));
            }
            stream = builder.create<relalg::SortOp>(loc, streamType(), stream, builder.getArrayAttr(sortSpecs));
        }
        if (query.offset) stream = builder.create<relalg::OffsetOp>(loc, streamType(), static_cast<int32_t>(*query.offset), stream);
        if (query.limit) stream = builder.create<relalg::LimitOp>(loc, streamType(), static_cast<int32_t>(*query.limit), stream);
        return stream;
    }

    mlir::Value computeOrderKeys(const std::vector<ast::BoundOrderKey>& keys, mlir::Value stream) {
        const ast::BoundOrderKey* first = nullptr;
        for (const auto& key : keys) {
            if (key.expression && !first) first = &key;
        }
        if (!first) return stream;
        auto loc = locOf(first->loc);
        auto* block = new mlir::Block;
        mlir::Value tuple = block->addArgument(tuples::TupleType::get(ctxt), loc);
        llvm::SmallVector<mlir::Attribute> computedCols;
        {
            mlir::OpBuilder::InsertionGuard guard(builder);
            builder.setInsertionPointToStart(block);
            llvm::SmallVector<mlir::Value> values;
            for (const auto& key : keys) {
                if (!key.expression) continue;
                values.push_back(expressionTranslator(key.resolution).translateValue(*key.expression, tuple));
                computedCols.push_back(key.column->createDef(builder, colMgr));
            }
            builder.create<tuples::ReturnOp>(loc, values);
        }
        auto mapOp = builder.create<relalg::MapOp>(loc, streamType(), stream, builder.getArrayAttr(computedCols));
        mapOp.getPredicate().push_back(block);
        return mapOp.getResult();
    }

    mlir::Value computeColumns(const std::vector<ast::BoundComputation>& computations, mlir::Value stream, mlir::Location loc) {
        if (computations.empty()) return stream;
        llvm::SmallVector<mlir::Attribute> defs;
        for (const auto& computation : computations) defs.push_back(computation.target->createDef(builder, colMgr));
        auto mapOp = builder.create<relalg::MapOp>(loc, streamType(), stream, builder.getArrayAttr(defs));
        auto* block = new mlir::Block;
        mapOp.getPredicate().push_back(block);
        mlir::Value tuple = block->addArgument(tuples::TupleType::get(ctxt), loc);
        mlir::OpBuilder::InsertionGuard guard(builder);
        builder.setInsertionPointToStart(block);
        llvm::SmallVector<mlir::Value> values;
        for (const auto& computation : computations) {
            auto translator = expressionTranslator(computation.value.resolution);
            const auto& expression = *computation.value.expression;
            values.push_back(computation.target->kind == VariableKind::BINDING ? translator.translateBindValue(expression, tuple) : translator.translateValue(expression, tuple));
        }
        builder.create<tuples::ReturnOp>(loc, values);
        return mapOp.getResult();
    }

    //===------------------------------------------------------------------===//
    // Aggregation
    //===------------------------------------------------------------------===//

    static bool needsPostProcessing(ast::AggregateType function) {
        return function == ast::AggregateType::COUNT || function == ast::AggregateType::AVG || function == ast::AggregateType::GROUP_CONCAT;
    }

    mlir::Value translateAggregation(const ast::BoundAggregation& aggregation, mlir::Value stream) {
        auto loc = locOf(aggregation.loc);
        auto variantType = variant::VariantType::get(ctxt);
        auto nullableVariantType = db::NullableType::get(ctxt, variantType);
        auto i64Type = builder.getI64Type();
        stream = computeColumns(aggregation.arguments, stream, loc);

        llvm::SmallVector<mlir::Attribute> groupRefs;
        for (const auto& key : aggregation.groupKeys) groupRefs.push_back(key->createRef(builder, colMgr));

        const size_t n = aggregation.aggregates.size();
        std::vector<tuples::ColumnDefAttr> rawDefs(n);
        std::vector<tuples::ColumnDefAttr> countDefs(n);
        llvm::SmallVector<mlir::Attribute> computedCols;
        auto block = std::make_unique<mlir::Block>();
        mlir::Value relation = block->addArgument(streamType(), loc);
        block->addArgument(tuples::TupleType::get(ctxt), loc);
        {
            mlir::OpBuilder::InsertionGuard guard(builder);
            builder.setInsertionPointToStart(block.get());
            std::map<const VariableReference*, mlir::Value> distinctRelations;
            llvm::SmallVector<mlir::Value> results;
            for (size_t i = 0; i < n; i++) {
                const auto& aggregate = aggregation.aggregates[i];
                auto aggregateLoc = locOf(aggregate.loc);
                tuples::ColumnRefAttr argument = aggregate.argument ? aggregate.argument->createRef(builder, colMgr) : tuples::ColumnRefAttr();
                mlir::Value input = relation;
                if (aggregate.distinct) {
                    auto& distinct = distinctRelations[aggregate.argument.get()];
                    if (!distinct) {
                        llvm::SmallVector<mlir::Attribute> columns;
                        if (aggregate.argument) {
                            columns.push_back(argument);
                        } else {
                            for (const auto& variable : aggregation.solution) columns.push_back(variable->createRef(builder, colMgr));
                        }
                        distinct = builder.create<relalg::ProjectionOp>(aggregateLoc, relalg::SetSemantic::distinct, relation, builder.getArrayAttr(columns));
                    }
                    input = distinct;
                }
                mlir::Value result;
                switch (aggregate.function) {
                    case ast::AggregateType::COUNT:
                        if (aggregate.argument) {
                            result = builder.create<relalg::AggrFuncOp>(aggregateLoc, i64Type, relalg::AggrFunc::count, input, argument);
                        } else {
                            result = builder.create<relalg::CountRowsOp>(aggregateLoc, i64Type, input);
                        }
                        break;
                    case ast::AggregateType::SUM:
                        result = builder.create<relalg::AggrFuncOp>(aggregateLoc, variantType, relalg::AggrFunc::sum, input, argument);
                        break;
                    case ast::AggregateType::AVG: {
                        result = builder.create<relalg::AggrFuncOp>(aggregateLoc, variantType, relalg::AggrFunc::sum, input, argument);
                        countDefs[i] = colMgr.createDef(aggregate.result->scope, aggregate.result->name + "_count");
                        countDefs[i].getColumn().type = i64Type;
                        computedCols.push_back(countDefs[i]);
                        results.push_back(builder.create<relalg::AggrFuncOp>(aggregateLoc, i64Type, relalg::AggrFunc::count, input, argument));
                        break;
                    }
                    case ast::AggregateType::MIN:
                        result = builder.create<relalg::AggrFuncOp>(aggregateLoc, nullableVariantType, relalg::AggrFunc::min, input, argument);
                        break;
                    case ast::AggregateType::MAX:
                        result = builder.create<relalg::AggrFuncOp>(aggregateLoc, nullableVariantType, relalg::AggrFunc::max, input, argument);
                        break;
                    case ast::AggregateType::SAMPLE:
                        result = builder.create<relalg::AggrFuncOp>(aggregateLoc, nullableVariantType, relalg::AggrFunc::any, input, argument);
                        break;
                    case ast::AggregateType::GROUP_CONCAT: {
                        auto concat = builder.create<relalg::AggrFuncOp>(aggregateLoc, nullableVariantType, relalg::AggrFunc::group_concat, input, argument);
                        concat->setAttr("separator", builder.getStringAttr(aggregate.separator));
                        result = concat;
                        break;
                    }
                }
                if (needsPostProcessing(aggregate.function)) {
                    rawDefs[i] = colMgr.createDef(aggregate.result->scope, aggregate.result->name + "_raw");
                    rawDefs[i].getColumn().type = result.getType();
                } else {
                    rawDefs[i] = aggregate.result->createDef(builder, colMgr);
                }
                computedCols.push_back(rawDefs[i]);
                results.push_back(result);
            }
            builder.create<tuples::ReturnOp>(loc, results);
        }
        auto aggregationOp = builder.create<relalg::AggregationOp>(loc, streamType(), stream, builder.getArrayAttr(groupRefs), builder.getArrayAttr(computedCols));
        aggregationOp.getAggrFunc().push_back(block.release());
        stream = postProcessAggregates(aggregation, rawDefs, countDefs, aggregationOp.getResult(), loc);

        if (!aggregation.having.empty()) {
            auto selection = builder.create<relalg::SelectionOp>(loc, streamType(), stream);
            auto* predicateBlock = new mlir::Block;
            selection.getPredicate().push_back(predicateBlock);
            mlir::Value tuple = predicateBlock->addArgument(tuples::TupleType::get(ctxt), loc);
            mlir::OpBuilder::InsertionGuard guard(builder);
            builder.setInsertionPointToStart(predicateBlock);
            llvm::SmallVector<mlir::Value> predicates;
            for (const auto& condition : aggregation.having) {
                predicates.push_back(expressionTranslator(condition.resolution).translateConstraint(*condition.expression, tuple));
            }
            mlir::Value predicate = predicates.size() == 1 ? predicates.front() : builder.create<db::AndOp>(loc, predicates).getResult();
            builder.create<tuples::ReturnOp>(loc, predicate);
            stream = selection.getResult();
        }
        return stream;
    }

    mlir::Value postProcessAggregates(const ast::BoundAggregation& aggregation, const std::vector<tuples::ColumnDefAttr>& rawDefs,
        const std::vector<tuples::ColumnDefAttr>& countDefs, mlir::Value stream, mlir::Location loc) {
            auto variantType = variant::VariantType::get(ctxt);
            auto nullableVariantType = db::NullableType::get(ctxt, variantType);
            auto i64Type = builder.getI64Type();
            llvm::SmallVector<mlir::Attribute> defs;
            for (const auto& aggregate : aggregation.aggregates) {
                if (needsPostProcessing(aggregate.function)) defs.push_back(aggregate.result->createDef(builder, colMgr));
            }
            if (defs.empty()) return stream;
            auto mapOp = builder.create<relalg::MapOp>(loc, streamType(), stream, builder.getArrayAttr(defs));
            auto* block = new mlir::Block;
            mapOp.getPredicate().push_back(block);
            mlir::Value tuple = block->addArgument(tuples::TupleType::get(ctxt), loc);
            mlir::OpBuilder::InsertionGuard guard(builder);
            builder.setInsertionPointToStart(block);
            llvm::SmallVector<mlir::Value> values;
            for (size_t i = 0; i < aggregation.aggregates.size(); i++) {
                const auto& aggregate = aggregation.aggregates[i];
                if (!needsPostProcessing(aggregate.function)) continue;
                auto raw = colMgr.createRef(rawDefs[i].getColumnPtr().get());
                switch (aggregate.function) {
                    case ast::AggregateType::COUNT: {
                        mlir::Value count = builder.create<tuples::GetColumnOp>(loc, i64Type, raw, tuple);
                        values.push_back(builder.create<variant::CreateScalarOp>(loc, variantType, count));
                        break;
                    }
                    case ast::AggregateType::GROUP_CONCAT: {
                        mlir::Value concat = builder.create<tuples::GetColumnOp>(loc, nullableVariantType, raw, tuple);
                        mlir::Value isNull = builder.create<db::IsNullOp>(loc, concat);
                        mlir::Value value = builder.create<db::NullableGetVal>(loc, concat);
                        mlir::Value emptyString = builder.create<db::ConstantOp>(loc, db::StringType::get(ctxt), builder.getStringAttr(""));
                        mlir::Value empty = builder.create<variant::CreateScalarOp>(loc, variantType, emptyString);
                        values.push_back(builder.create<mlir::arith::SelectOp>(loc, isNull, empty, value));
                        break;
                    }
                    case ast::AggregateType::AVG: {
                        mlir::Value sum = builder.create<tuples::GetColumnOp>(loc, variantType, raw, tuple);
                        mlir::Value count = builder.create<tuples::GetColumnOp>(loc, i64Type, colMgr.createRef(countDefs[i].getColumnPtr().get()), tuple);
                        mlir::Value zero = builder.create<mlir::arith::ConstantIntOp>(loc, 0, 64);
                        mlir::Value one = builder.create<mlir::arith::ConstantIntOp>(loc, 1, 64);
                        mlir::Value isEmpty = builder.create<mlir::arith::CmpIOp>(loc, mlir::arith::CmpIPredicate::eq, count, zero);
                        mlir::Value divisor = builder.create<mlir::arith::SelectOp>(loc, isEmpty, one, count);
                        mlir::Value divisorTerm = builder.create<variant::CreateScalarOp>(loc, variantType, divisor);
                        values.push_back(builder.create<variant::ArithOp>(loc, variantType, variant::VariantArithPredicate::div, sum, divisorTerm));
                        break;
                    }
                    default:
                        llvm_unreachable("aggregate without post-processing");
                }
            }
            builder.create<tuples::ReturnOp>(loc, values);
            return mapOp.getResult();
    }

    //===------------------------------------------------------------------===//
    // Graph patterns
    //===------------------------------------------------------------------===//

    mlir::Value translateGroup(const ast::BoundGroup& group, mlir::Value input) {
        auto loc = locOf(group.loc);
        mlir::Operation* patternOp;
        if (group.kind == ast::GroupKind::OPTIONAL) {
            patternOp = builder.create<gpm::OptionalGraphPatternOp>(loc, streamType(), input);
        } else {
            patternOp = builder.create<gpm::BasicGraphPatternOp>(loc, streamType(), input);
        }
        translatePatternBody(group, patternOp->getRegion(0));
        return patternOp->getResult(0);
    }

    void translatePatternBody(const ast::BoundGroup& group, mlir::Region& region) {
        auto loc = locOf(group.loc);
        auto* block = new mlir::Block;
        mlir::Value stream = block->addArgument(streamType(), loc);
        region.push_back(block);
        mlir::OpBuilder::InsertionGuard guard(builder);
        builder.setInsertionPointToStart(block);
        for (const auto& element : group.elements) stream = translateElement(*element, stream);
        builder.create<tuples::ReturnOp>(loc, stream);
    }

    mlir::Value translateElement(const ast::BoundPattern& element, mlir::Value stream) {
        switch (element.type) {
            case ast::BoundPatternType::TRIPLE: return translateTriple(as<ast::BoundTriple>(element), stream);
            case ast::BoundPatternType::PATH: return translatePath(as<ast::BoundPath>(element), stream);
            case ast::BoundPatternType::GROUP: return translateGroup(as<ast::BoundGroup>(element), stream);
            case ast::BoundPatternType::UNION: return translateUnion(as<ast::BoundUnion>(element), stream);
            case ast::BoundPatternType::TRUTH: return translateTruth(as<ast::BoundTruth>(element), stream);
            case ast::BoundPatternType::FILTER: return translateFilter(as<ast::BoundFilter>(element), stream);
            case ast::BoundPatternType::EXTEND: return translateExtend(as<ast::BoundExtend>(element), stream);
        }
        llvm_unreachable("invalid BoundPatternType");
    }

    mlir::Attribute termAttr(const ast::BoundTerm& term) {
        switch (term.kind) {
            case ast::BoundTerm::Kind::VARIABLE:
                if (term.isDefinition) return gpm::VariableTermAttr::get(ctxt, term.variable->createDef(builder, colMgr));
                return gpm::VariableTermAttr::get(ctxt, term.variable->createRef(builder, colMgr));
            case ast::BoundTerm::Kind::IRI:
                return gpm::IdentifierTermAttr::get(ctxt, builder.getStringAttr(term.value));
            case ast::BoundTerm::Kind::BLANK_NODE:
                return gpm::BNodeTermAttr::get(ctxt, builder.getStringAttr(term.value));
        }
        llvm_unreachable("invalid BoundTerm kind");
    }

    tuples::ColumnRefAttr graphRef(const ast::GraphReference& graph) { return colMgr.createRef("graphs", graph.alias); }

    mlir::Value translateTriple(const ast::BoundTriple& triple, mlir::Value stream) {
        auto s = termAttr(triple.subject);
        auto p = termAttr(triple.predicate);
        auto o = termAttr(triple.object);
        return builder.create<gpm::TriplePatternOp>(locOf(triple.loc), streamType(), stream, graphRef(*triple.graph), s, p, o, tuples::ColumnDefAttr());
    }

    mlir::Value translatePath(const ast::BoundPath& path, mlir::Value stream) {
        llvm::SmallVector<mlir::Attribute> predicates;
        for (const auto& iri : path.predicates) predicates.push_back(gpm::IdentifierTermAttr::get(ctxt, builder.getStringAttr(iri)));
        auto s = termAttr(path.subject);
        auto o = termAttr(path.object);
        return builder.create<gpm::PathOp>(locOf(path.loc), streamType(), stream, graphRef(*path.graph), s, o, builder.getArrayAttr(predicates), builder.getI64IntegerAttr(path.minLength));
    }

    mlir::Value translateUnion(const ast::BoundUnion& unionPattern, mlir::Value stream) {
        llvm::SmallVector<mlir::Value> branches;
        for (const auto& branch : unionPattern.branches) branches.push_back(translateGroup(*branch, stream));
        auto entry = [&](const std::shared_ptr<VariableReference>& column) -> mlir::Attribute {
            return column ? static_cast<mlir::Attribute>(column->createRef(builder, colMgr)) : static_cast<mlir::Attribute>(builder.getUnitAttr());
        };
        mlir::Value merged = branches.front();
        for (size_t i = 0; i < unionPattern.merges.size(); i++) {
            llvm::SmallVector<mlir::Attribute> mapping;
            for (const auto& column : unionPattern.merges[i].columns) {
                mapping.push_back(column.merged->createDef(builder, colMgr, builder.getArrayAttr({entry(column.left), entry(column.right)})));
            }
            merged = builder.create<gpm::BagOp>(locOf(unionPattern.loc), streamType(), merged, branches[i + 1], builder.getArrayAttr(mapping));
        }
        return merged;
    }

    static gpm::TNorm tnormOf(ast::TNormType tnorm) {
        switch (tnorm) {
            case ast::TNormType::PRODUCT: return gpm::TNorm::product;
        }
        llvm_unreachable("invalid TNormType");
    }

    static gpm::Hedge hedgeOf(ast::HedgeType hedge) {
        switch (hedge) {
            case ast::HedgeType::VERY: return gpm::Hedge::very;
            case ast::HedgeType::EXTREMELY: return gpm::Hedge::extremely;
            case ast::HedgeType::MORE_OR_LESS: return gpm::Hedge::more_or_less;
            case ast::HedgeType::NOT: return gpm::Hedge::negation;
            case ast::HedgeType::CUSTOM: break;
        }
        llvm_unreachable("custom hedges are rejected by the analyzer");
    }

    mlir::Value translateTruth(const ast::BoundTruth& truth, mlir::Value stream) {
        auto target = truth.target ? truth.target->createDef(builder, colMgr) : tuples::ColumnDefAttr();
        auto threshold = truth.threshold ? builder.getF32FloatAttr(*truth.threshold) : mlir::FloatAttr();
        auto hedge = truth.hedge ? gpm::HedgeAttr::get(ctxt, hedgeOf(*truth.hedge)) : gpm::HedgeAttr();
        auto fuzzyOp = builder.create<gpm::FuzzyGraphPatternOp>(locOf(truth.loc), streamType(), stream, gpm::TNormAttr::get(ctxt, tnormOf(truth.tnorm)), target, threshold, hedge);
        translatePatternBody(*truth.pattern, fuzzyOp.getPattern());
        return fuzzyOp.getRes();
    }

    ExpressionTranslator expressionTranslator(const VariableMapping& resolution) {
        return ExpressionTranslator(builder, terms, [this, &resolution](const std::string& name) -> std::optional<tuples::ColumnRefAttr> {
            auto it = resolution.find(name);
            if (it == resolution.end()) return std::nullopt;
            return it->second->createRef(builder, colMgr);
        });
    }

    mlir::Value translateFilter(const ast::BoundFilter& filter, mlir::Value stream) {
        auto loc = locOf(filter.loc);
        auto filterOp = builder.create<gpm::FilterOp>(loc, streamType(), stream);
        auto* block = new mlir::Block;
        mlir::Value tuple = block->addArgument(tuples::TupleType::get(ctxt), loc);
        filterOp.getPredicate().push_back(block);
        {
            mlir::OpBuilder::InsertionGuard guard(builder);
            builder.setInsertionPointToStart(block);
            mlir::Value predicate = expressionTranslator(filter.resolution).translateConstraint(*filter.constraint, tuple);
            builder.create<tuples::ReturnOp>(loc, predicate);
        }
        return filterOp.getRes();
    }

    mlir::Value translateExtend(const ast::BoundExtend& extend, mlir::Value stream) {
        auto loc = locOf(extend.loc);
        auto extendOp = builder.create<gpm::ExtendOp>(loc, streamType(), stream, extend.target->createDef(builder, colMgr));
        auto* block = new mlir::Block;
        mlir::Value tuple = block->addArgument(tuples::TupleType::get(ctxt), loc);
        extendOp.getExpression().push_back(block);
        {
            mlir::OpBuilder::InsertionGuard guard(builder);
            builder.setInsertionPointToStart(block);
            mlir::Value value = expressionTranslator(extend.resolution).translateBindValue(*extend.expression, tuple);
            builder.create<tuples::ReturnOp>(loc, value);
        }
        return extendOp.getRes();
    }

    mlir::MLIRContext* ctxt;
    mlir::OpBuilder& builder;
    tuples::ColumnManager& colMgr;
    subop::MemberManager& memMgr;
    TermResolver terms;
};
} // namespace

void registerSparqlToGpmDialects(mlir::MLIRContext& context) {
    mlir::DialectRegistry registry;
    registry.insert<mlir::BuiltinDialect, relalg::RelAlgDialect, subop::SubOperatorDialect, tuples::TupleStreamDialect, db::DBDialect,
                    mlir::func::FuncDialect, mlir::arith::ArithDialect, mlir::memref::MemRefDialect, util::UtilDialect, mlir::scf::SCFDialect,
                    mlir::LLVM::LLVMDialect, gpm::GPMDialect, gsubop::GraphSubOpDialect, variant::VariantDialect>();
    context.appendDialectRegistry(registry);
    context.loadAllAvailableDialects();
}

mlir::OwningOpRef<mlir::ModuleOp> translateToGpm(mlir::MLIRContext& context, const ast::BoundQuery& query) {
    mlir::OpBuilder builder(&context);
    auto loc = builder.getUnknownLoc();
    mlir::OwningOpRef<mlir::ModuleOp> module = mlir::ModuleOp::create(loc);
    builder.setInsertionPointToStart(module->getBody());
    auto funcOp = builder.create<mlir::func::FuncOp>(loc, "main", builder.getFunctionType({}, {}));
    builder.setInsertionPointToStart(funcOp.addEntryBlock());

    SparqlMLIRTranslator(context, builder).translate(query);
    builder.create<mlir::func::ReturnOp>(loc);
    return module;
}

mlir::OwningOpRef<mlir::ModuleOp> translateToGpm(mlir::MLIRContext& context, ast::QueryNode& query, const DatasetEnvironment& environment) {
    const auto& [defaultGraphs, namedGraphs] = environment.request;
    if (!defaultGraphs.empty() || !namedGraphs.empty()) {
        query.datasetClauses.clear();
        for (const auto& iri : defaultGraphs) query.datasetClauses.push_back(std::make_shared<ast::DatasetClause>(false, std::make_shared<ast::Iri>(iri)));
        for (const auto& iri : namedGraphs) query.datasetClauses.push_back(std::make_shared<ast::DatasetClause>(true, std::make_shared<ast::Iri>(iri)));
    }
    SparqlCanonicalizer().canonicalize(query, environment);
    auto bound = SparqlAnalyzer(environment).analyze(query);
    return translateToGpm(context, *bound);
}

void translateSparqlToGpm(const std::string& query, llvm::raw_ostream& out, const DatasetEnvironment& environment) {
    SparqlDriver driver;
    driver.parse(query, false);
    mlir::MLIRContext context;
    registerSparqlToGpmDialects(context);
    auto module = translateToGpm(context, *driver.result, environment);
    mlir::OpPrintingFlags flags;
    flags.assumeVerified();
    module->print(out, flags);
}

std::string translateSparqlToGpmString(const std::string& query, const DatasetEnvironment& environment) {
    std::string result;
    llvm::raw_string_ostream out(result);
    translateSparqlToGpm(query, out, environment);
    return result;
}

} // namespace gengodb::sparql
