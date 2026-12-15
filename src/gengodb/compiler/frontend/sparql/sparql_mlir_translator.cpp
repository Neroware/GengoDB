#include "gengodb/compiler/frontend/sparql/sparql_mlir_translator.h"

#include "gengodb/compiler/Dialect/GPM/IR/GPMDialect.h"
#include "gengodb/compiler/Dialect/GPM/IR/GPMOps.h"
#include "gengodb/compiler/Dialect/GPM/IR/GPMOpsAttributes.h"
#include "gengodb/compiler/Dialect/GPM/IR/GPMOpsTypes.h"
#include "gengodb/compiler/Dialect/GraphSubOp/GraphSubOpDialect.h"
#include "gengodb/compiler/Dialect/Variant/VariantDialect.h"
#include "gengodb/compiler/frontend/sparql/driver.h"
#include "gengodb/compiler/frontend/sparql/expression_translator.h"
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
            mlir::Value stream = translateGroup(*query.where, rootInput);

            llvm::SmallVector<mlir::Attribute> outRefs;
            for (const auto& item : query.projection) outRefs.push_back(item.variable->createRef(builder, colMgr));
            stream = applySolutionModifiers(query, stream, outRefs);

            llvm::SmallVector<subop::Member> members;
            llvm::SmallVector<mlir::Attribute> colNames;
            for (size_t i = 0; i < query.projection.size(); i++) {
                members.push_back(memMgr.createMember("col" + std::to_string(i + 1), db::StringType::get(ctxt)));
                colNames.push_back(builder.getStringAttr(query.projection[i].name));
            }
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
        auto* block = new mlir::Block;
        mlir::Value stream = block->addArgument(streamType(), loc);
        patternOp->getRegion(0).push_back(block);
        {
            mlir::OpBuilder::InsertionGuard guard(builder);
            builder.setInsertionPointToStart(block);
            for (const auto& element : group.elements) stream = translateElement(*element, stream);
            builder.create<tuples::ReturnOp>(loc, stream);
        }
        return patternOp->getResult(0);
    }

    mlir::Value translateElement(const ast::BoundPattern& element, mlir::Value stream) {
        switch (element.type) {
            case ast::BoundPatternType::TRIPLE: return translateTriple(as<ast::BoundTriple>(element), stream);
            case ast::BoundPatternType::PATH: return translatePath(as<ast::BoundPath>(element), stream);
            case ast::BoundPatternType::GROUP: return translateGroup(as<ast::BoundGroup>(element), stream);
            case ast::BoundPatternType::UNION: return translateUnion(as<ast::BoundUnion>(element), stream);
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

mlir::OwningOpRef<mlir::ModuleOp> translateToGpm(mlir::MLIRContext& context, ast::QueryNode& query, const std::string& defaultGraph) {
    SparqlCanonicalizer().canonicalize(query);
    auto bound = SparqlAnalyzer(defaultGraph).analyze(query);
    return translateToGpm(context, *bound);
}

void translateSparqlToGpm(const std::string& query, llvm::raw_ostream& out, const std::string& defaultGraph) {
    SparqlDriver driver;
    driver.parse(query, false);
    mlir::MLIRContext context;
    registerSparqlToGpmDialects(context);
    auto module = translateToGpm(context, *driver.result, defaultGraph);
    mlir::OpPrintingFlags flags;
    flags.assumeVerified();
    module->print(out, flags);
}

std::string translateSparqlToGpmString(const std::string& query, const std::string& defaultGraph) {
    std::string result;
    llvm::raw_string_ostream out(result);
    translateSparqlToGpm(query, out, defaultGraph);
    return result;
}

} // namespace gengodb::sparql
