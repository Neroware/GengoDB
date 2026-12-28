#ifndef GENGODB_COMPILER_CONVERSION_GPMTOSUBOP_TRIPLEEMITTER_H
#define GENGODB_COMPILER_CONVERSION_GPMTOSUBOP_TRIPLEEMITTER_H

#include "gengodb/compiler/Conversion/GPMToSubOp/helpers.h"
#include "gengodb/compiler/Dialect/GraphSubOp/GraphSubOps.h"

namespace gengodb::compiler::dialect::gpm::lowering {
using namespace lingodb::compiler::dialect;
struct NamedGraph {
    gsubop::GraphType graphType;
    tuples::Column* nodeSetColumn;
    tuples::Column* edgeSetColumn;
    mlir::Value externalGraph;
};
using NamedGraphMapper = llvm::DenseMap<mlir::SymbolRefAttr, NamedGraph>;
constexpr llvm::StringLiteral kGraphIdxExpId = "graphIndexExpand";

struct GraphHelper {
    GraphHelper(mlir::OpBuilder& builder, mlir::Location loc)
        : builder(builder), loc(loc), ctxt(builder.getContext()), 
        columnManager(ctxt->getLoadedDialect<tuples::TupleStreamDialect>()->getColumnManager()) {}
    inline gsubop::CreateIdentifierOp createIdentifier(const std::string& graph, gpm::IdentifierTermAttr ident, std::optional<size_t> paramId) {
        auto identOp = builder.create<gsubop::CreateIdentifierOp>(loc, gsubop::IdentifierType::get(builder.getContext()), graph, ident.getIdent());
        if (paramId) identOp->setAttr(relalg::kQueryParamsAttrName, relalg::makeQueryParamsAttr(builder.getContext(), *paramId, ident.getIdent()));
        return identOp;
    }
    inline mlir::Value attach(mlir::Value stream, llvm::ArrayRef<tuples::ColumnRefAttr> columns, llvm::function_ref<mlir::Value(mlir::Value, mlir::ValueRange)> buildInner) {
        llvm::SmallVector<mlir::Attribute> refs(columns.begin(), columns.end());
        auto nestedMapOp = builder.create<subop::NestedMapOp>(loc, tuples::TupleStreamType::get(ctxt), stream, builder.getArrayAttr(refs));
        auto* block = new mlir::Block;
        auto tuple = block->addArgument(tuples::TupleType::get(ctxt), loc);
        for (auto ref : columns) block->addArgument(ref.getColumn().type, loc);
        nestedMapOp.getRegion().push_back(block);
        mlir::OpBuilder::InsertionGuard guard(builder);
        builder.setInsertionPointToStart(block);
        builder.create<tuples::ReturnOp>(loc, buildInner(tuple, block->getArguments().drop_front()));
        return nestedMapOp.getRes();
    }
    inline mlir::Value attachGraph(mlir::Value graphStream, const NamedGraph& graph, llvm::function_ref<mlir::Value(mlir::Value, mlir::Value, mlir::Value)> buildInner) {
        return attach(graphStream, {columnManager.createRef(graph.nodeSetColumn), columnManager.createRef(graph.edgeSetColumn)},
            [&](mlir::Value tuple, mlir::ValueRange args) { return buildInner(tuple, args[0], args[1]); });
    }
    inline mlir::Value nodeId(mlir::Value stream, tuples::ColumnRefAttr nodeRef, gsubop::NodeRefType nodeRefType, tuples::ColumnRefAttr& idRef) {
        auto [idDef, ref] = helpers::createColumn(builder.getI32Type(), "path", "id");
        idRef = ref;
        return builder.create<subop::GatherOp>(loc, stream, nodeRef, helpers::createColumnDefMemberMappingAttr(ctxt, {{nodeRefType.getNodeMembers().getMembers()[0], idDef}}));
    }

    private:
    mlir::OpBuilder& builder;
    mlir::Location loc;
    mlir::MLIRContext* ctxt;
    tuples::ColumnManager& columnManager;
};


struct GraphPatternHelper {
    using AnchorT = std::variant<IdentifierTermAttr, tuples::ColumnRefAttr>;
    using BuildKeyFn = llvm::function_ref<mlir::Value(mlir::OpBuilder&, mlir::Value, mlir::ValueRange)>;
    using RefApplyFn = llvm::function_ref<mlir::Value(mlir::Value, tuples::ColumnRefAttr)>;
    enum EdgeDirection { Incoming, Outgoing };

    GraphPatternHelper(mlir::ConversionPatternRewriter& rewriter, NamedGraphMapper& graphs, mlir::Operation* op, tuples::ColumnRefAttr graphRefAttr)
        : rewriter(rewriter), ctxt(rewriter.getContext()), op(op),
        columnManager(ctxt->getLoadedDialect<tuples::TupleStreamDialect>()->getColumnManager()),
        memberManager(ctxt->getLoadedDialect<subop::SubOperatorDialect>()->getMemberManager()),
        graphs(graphs), loc(op->getLoc()), graphHelper(rewriter, loc), graphRefAttr(graphRefAttr), graphName(graphRefAttr.getName()) {
            std::tie(group, graph) = helpers::splitGraphRef(graphRefAttr);
            assert(graphs.count(graphName) && "graph must already be lowered");
    }
    mlir::Value emitNodeToEdge(mlir::Value stream, AnchorT anchor, EdgeDirection direction, gsubop::EdgeRefType& edgeRefType, tuples::ColumnRefAttr& edgeRef, std::optional<size_t> paramId = std::nullopt);
    mlir::Value emitEdgeToNode(mlir::Value stream, tuples::ColumnRefAttr edgeRef, subop::Member nodeMember, tuples::ColumnRefAttr& rawRef);
    mlir::Value scanEdges(mlir::Value stream, gsubop::EdgeRefType& edgeRefType, tuples::ColumnRefAttr& edgeRef);
    mlir::Value scanEdges(mlir::Value stream, tuples::ColumnRefAttr edgesRef, gsubop::EdgeRefType& edgeRefType, tuples::ColumnRefAttr& edgeRefColumnRef);
    mlir::Value filterByIdentifier(mlir::Value stream, tuples::ColumnRefAttr ref, IdentifierTermAttr ident, std::optional<size_t> paramId = std::nullopt);
    mlir::Value filterByIdentifier(mlir::Value stream, tuples::ColumnRefAttr identRef);
    mlir::Value filterByIdentifiers(mlir::Value stream, tuples::ColumnRefAttr edgeRef, llvm::ArrayRef<mlir::Attribute> predicates);
    mlir::Value wrapNode(mlir::Value stream, tuples::ColumnRefAttr rawRef, tuples::ColumnDefAttr variantDef);
    mlir::Value wrapEdge(mlir::Value stream, tuples::ColumnRefAttr edgeRef, tuples::ColumnDefAttr variantDef);
    mlir::Value resolveNode(mlir::Value stream, tuples::ColumnRefAttr nodeVariantRef, gsubop::NodeRefType& nodeRefType, tuples::ColumnRefAttr& nodeRef);
    mlir::Value resolveEdge(mlir::Value stream, tuples::ColumnRefAttr edgeVariantRef, gsubop::EdgeRefType& edgeRefType, tuples::ColumnRefAttr& edgeRef);
    mlir::Value lookupNode(mlir::Value stream, llvm::ArrayRef<tuples::ColumnRefAttr> columns, mlir::Type keyType,
        gsubop::NodeRefType& nodeRefType, tuples::ColumnRefAttr& nodeRef, BuildKeyFn buildKey, RefApplyFn refineScan = nullptr, RefApplyFn refineLookup = nullptr);
    mlir::Value lookupNode(mlir::Value stream, tuples::ColumnRefAttr idRef, gsubop::NodeRefType& nodeRefType, tuples::ColumnRefAttr& nodeRef);
    mlir::Value lookupEdge(mlir::Value stream, llvm::ArrayRef<tuples::ColumnRefAttr> columns, mlir::Type keyType,
        gsubop::EdgeRefType& edgeRefType, tuples::ColumnRefAttr& edgeRef, BuildKeyFn buildKey, RefApplyFn refineScan = nullptr, RefApplyFn refineLookup = nullptr);
    mlir::Value nodeId(mlir::Value stream, IdentifierTermAttr ident, tuples::ColumnRefAttr& idRef, std::optional<size_t> paramId = std::nullopt);
    mlir::Value lookupPredicate(mlir::Value stream, tuples::ColumnRefAttr edgeRef, tuples::ColumnRefAttr& rawRef);
    mlir::Value nodeEdges(mlir::Value stream, tuples::ColumnRefAttr nodeIdRef, EdgeDirection direction, gsubop::EdgeRefType& edgeRefType, tuples::ColumnRefAttr& edgeRef);
    mlir::Value step(mlir::Value stream, tuples::ColumnRefAttr fromRef, bool outgoing, llvm::ArrayRef<mlir::Attribute> predicates, tuples::ColumnRefAttr& toRef);

    void setUseEdgeWeights(bool useEdgeWeights) { this->useEdgeWeights = useEdgeWeights; }
    std::pair<std::string, std::string> getGraphName() const { return {group, graph}; }
    NamedGraph& getGraph() const { return graphs[graphName]; }

    protected:
    mlir::ConversionPatternRewriter& rewriter;
    mlir::MLIRContext* ctxt;
    mlir::Operation* op;
    tuples::ColumnManager& columnManager;
    subop::MemberManager& memberManager;
    NamedGraphMapper& graphs;
    mlir::Location loc;
    GraphHelper graphHelper;
    tuples::ColumnRefAttr graphRefAttr;
    mlir::SymbolRefAttr graphName;
    std::string group, graph;
    bool useEdgeWeights = false;
}; // GraphPatternHelper

// Lowers a triple over a tuplestream that carries a graph's node/edge set columns (see NamedGraphMapper).
class TripleEmitter : public GraphPatternHelper {
    mlir::Attribute sTerm, pTerm, oTerm;
    tuples::ColumnDefAttr truthDegrAttr;
    llvm::DenseMap<const tuples::Column*, tuples::ColumnRefAttr> localTerms;
    std::array<std::optional<size_t>, 3> paramIds;

    public:
    template<typename OpTy>
    TripleEmitter(mlir::ConversionPatternRewriter& rewriter, NamedGraphMapper& graphs, OpTy op)
        : GraphPatternHelper(rewriter, graphs, op.getOperation(), op.getGraphRef()),
        sTerm(op.getS()), pTerm(op.getP()), oTerm(op.getO()), truthDegrAttr(op.getTruthDegrAttr()),
        paramIds{op.getParamId(TripleSlot::subject), op.getParamId(TripleSlot::predicate), op.getParamId(TripleSlot::object)} {}
    TripleEmitter(mlir::ConversionPatternRewriter& rewriter, NamedGraphMapper& graphs, mlir::Operation* op, mlir::DictionaryAttr triple);
    void bind(tuples::ColumnRefAttr anchorRef) {
        bind(&anchorRef.getColumn(), anchorRef);
    }
    void bind(const tuples::Column* tripleColumn, tuples::ColumnRefAttr boundRef) {
        localTerms[tripleColumn] = boundRef;
    }
    mlir::Value lower(mlir::Value stream, std::optional<TripleSlot> anchor = std::nullopt);

    private:
    AnchorT anchorAttr(mlir::Attribute term);
    mlir::Value filterVariantsEqual(mlir::Value stream, tuples::ColumnRefAttr left, tuples::ColumnRefAttr right);
    mlir::Value finish(mlir::Value stream, mlir::Attribute term, tuples::ColumnRefAttr rawRef);
    mlir::Value emitPredicate(mlir::Value stream, tuples::ColumnRefAttr edgeRef, std::optional<size_t> paramId = std::nullopt);
    mlir::Value emitTerm(mlir::Value stream, mlir::Attribute term, subop::Member nodeMember, tuples::ColumnRefAttr edgeRef, std::optional<size_t> paramId = std::nullopt);
    mlir::Value emitTruthDegree(mlir::Value stream, gsubop::EdgeRefType edgeRefType, tuples::ColumnRefAttr edgeRef);
}; // TripleEmitter

// Semi-naive fixpoint over the nodes of a graph. The state is a set of keys (tuples of node ids), starting from the anchors.
class ClosureEmitter : public GraphPatternHelper {
    public:
    struct VisitedSet {
        mlir::Value state;
        subop::MapType type;
        llvm::SmallVector<subop::Member> keys;
        subop::Member seen;
    };
    // extends a stream over the current frontier by the keys that are reachable in one step
    using StepFn = llvm::function_ref<mlir::Value(mlir::Value stream, llvm::ArrayRef<tuples::ColumnRefAttr> keys, llvm::SmallVector<tuples::ColumnRefAttr>& nextKeys)>;

    ClosureEmitter(mlir::ConversionPatternRewriter& rewriter, NamedGraphMapper& localGraphs, mlir::Operation* op, tuples::ColumnRefAttr graphRef,
        std::string prefix, llvm::ArrayRef<std::string> keyNames)
            : GraphPatternHelper(rewriter, localGraphs, op, graphRef), inputGraph(getGraph()), prefix(std::move(prefix)), keyNames(keyNames.begin(), keyNames.end()) {}

    void addAnchor(mlir::Value stream, tuples::ColumnRefAttr idRef) { anchors.push_back({stream, idRef}); }
    // every anchor n starts with the key (n, ..., n)
    mlir::Value emitFrontier(subop::Member& anchorKey, mlir::Value& anchors);
    VisitedSet emitVisited(const subop::Member& anchorKey, mlir::Value anchors, bool includeAnchors);
    void emitClosure(mlir::Value frontier, const VisitedSet& visited, StepFn buildStep);

    protected:
    subop::Member keyMember(const std::string& state, size_t i);
    llvm::SmallVector<subop::Member> keyMembers(const std::string& state);

    NamedGraph inputGraph;
    std::string prefix;
    llvm::SmallVector<std::string> keyNames;
    llvm::SmallVector<std::pair<mlir::Value, tuples::ColumnRefAttr>> anchors;
}; // ClosureEmitter

class PathPatternEmitter : public ClosureEmitter {
    public:
    struct PathTerm {
        const tuples::Column* column = nullptr;
        IdentifierTermAttr ident;
        std::optional<size_t> paramId;
    };
    PathPatternEmitter(mlir::ConversionPatternRewriter& rewriter, NamedGraphMapper& localGraphs, mlir::Operation* op, tuples::ColumnRefAttr graphRef,
        bool forward, bool zeroLength, llvm::ArrayRef<mlir::Attribute> predicates)
            : ClosureEmitter(rewriter, localGraphs, op, graphRef, "path", {"start", "node"}),
            forward(forward), zeroLength(zeroLength), predicates(predicates.begin(), predicates.end()) {}

    VisitedSet emitPaths();
    mlir::Value finish(mlir::Value stream, const VisitedSet& visited, const PathTerm& startNode, const PathTerm& endNode);

    private:
    bool forward, zeroLength;
    llvm::SmallVector<mlir::Attribute> predicates;
}; // PathPatternEmitter

// Concise Bounded Description without reifications: the closure over blank node objects, starting from the anchors.
class CbdEmitter : public ClosureEmitter {
    public:
    CbdEmitter(mlir::ConversionPatternRewriter& rewriter, NamedGraphMapper& localGraphs, mlir::Operation* op, tuples::ColumnRefAttr graphRef)
        : ClosureEmitter(rewriter, localGraphs, op, graphRef, "cbd", {"node"}) {}

    void addResource(IdentifierTermAttr ident, std::optional<size_t> paramId);
    // describes the nodes bound to the given columns; unbound values and values that are not nodes of the graph are skipped
    void addResources(mlir::Value stream, llvm::ArrayRef<tuples::ColumnRefAttr> columns);
    mlir::Value emitTriples(tuples::ColumnDefAttr subject, tuples::ColumnDefAttr predicate, tuples::ColumnDefAttr object);

    private:
    mlir::Value scanGraph(llvm::function_ref<mlir::Value()> buildInner);
    mlir::Value filterBlankNodes(mlir::Value stream, tuples::ColumnRefAttr nodeRef);
}; // CbdEmitter

} // namespace gengodb::compiler::dialect::gpm::lowering

#endif // GENGODB_COMPILER_CONVERSION_GPMTOSUBOP_TRIPLEEMITTER_H
