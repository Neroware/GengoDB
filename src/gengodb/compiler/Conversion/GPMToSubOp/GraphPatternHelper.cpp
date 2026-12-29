#include "gengodb/compiler/Conversion/GPMToSubOp/GraphPatternHelper.h"

#include "lingodb/compiler/Dialect/DB/IR/DBOps.h"
#include "lingodb/compiler/Dialect/SubOperator/Utils.h"
#include "gengodb/compiler/Dialect/GraphSubOp/GraphSubOps.h"
#include "lingodb/compiler/Dialect/RelAlg/Transforms/QueryParameters.h"

#include "mlir/Dialect/Arith/IR/Arith.h"

namespace gengodb::compiler::dialect::gpm::lowering {
using namespace lingodb::compiler::dialect;
using namespace helpers;

template <typename BuildIdentFn>
mlir::Value generateTupleStream(mlir::ConversionPatternRewriter& rewriter, mlir::Location loc, tuples::ColumnDefAttr def, BuildIdentFn buildIdent) {
    auto ctxt = rewriter.getContext();
    auto generateOp = rewriter.create<subop::GenerateOp>(loc, std::vector<mlir::Type>{
        tuples::TupleStreamType::get(ctxt), tuples::TupleStreamType::get(ctxt)}, rewriter.getArrayAttr({def}));
    auto* generateBlock = new mlir::Block;
    mlir::OpBuilder::InsertionGuard guard(rewriter);
    generateOp.getRegion().push_back(generateBlock);
    rewriter.setInsertionPointToStart(generateBlock);
    mlir::Value identValue = buildIdent(rewriter);
    rewriter.create<subop::GenerateEmitOp>(loc, mlir::ValueRange{identValue});
    rewriter.create<tuples::ReturnOp>(loc);
    return generateOp.getRes();
}
namespace {
mlir::Value scanNamedGraph(mlir::OpBuilder& builder, mlir::Location loc, NamedGraph& namedGraph, const std::string& group, const std::string& graph, bool uniqueScope = true) {
   auto& columnManager = builder.getContext()->getLoadedDialect<tuples::TupleStreamDialect>()->getColumnManager();
   auto nodeSetDef = createDef(columnManager, group, graph + "_vx", namedGraph.nodeSetColumn->type, uniqueScope);
   auto edgeSetDef = createDef(columnManager, group, graph + "_ex", namedGraph.edgeSetColumn->type, uniqueScope);
   namedGraph.nodeSetColumn = &nodeSetDef.getColumn();
   namedGraph.edgeSetColumn = &edgeSetDef.getColumn();
   return builder.create<gsubop::ScanGraphOp>(loc, namedGraph.externalGraph, nodeSetDef, edgeSetDef);
}
mlir::Block* createI32EqBlock(mlir::OpBuilder& builder, mlir::Location loc, unsigned numKeys) {
    auto* block = new mlir::Block;
    auto i32Type = builder.getI32Type();
    for (unsigned i = 0; i < 2 * numKeys; ++i) block->addArgument(i32Type, loc);
    mlir::OpBuilder::InsertionGuard guard(builder);
    builder.setInsertionPointToStart(block);
    mlir::Value result;
    for (unsigned i = 0; i < numKeys; ++i) {
        mlir::Value eq = builder.create<mlir::arith::CmpIOp>(
            loc, mlir::arith::CmpIPredicate::eq, block->getArgument(i), block->getArgument(numKeys + i));
        result = result ? builder.create<mlir::arith::AndIOp>(loc, result, eq).getResult() : eq;
    }
    builder.create<tuples::ReturnOp>(loc, result);
    return block;
}
mlir::Block* createInitBlock(mlir::OpBuilder& builder, mlir::Location loc, llvm::ArrayRef<std::pair<mlir::Type, int64_t>> values) {
   auto* block = new mlir::Block;
   mlir::OpBuilder::InsertionGuard guard(builder);
   builder.setInsertionPointToStart(block);
   llvm::SmallVector<mlir::Value> results;
   for (auto [type, value] : values) {
      results.push_back(builder.create<mlir::arith::ConstantIntOp>(loc, value, type));
   }
   builder.create<tuples::ReturnOp>(loc, results);
   return block;
}
mlir::Value filterIdsEqual(mlir::OpBuilder& rewriter, mlir::Location loc, mlir::Value stream, tuples::ColumnRefAttr left, tuples::ColumnRefAttr right) {
    auto* ctxt = rewriter.getContext();
    auto [eqDef, eqRef] = createColumn(rewriter.getI1Type(), "path", "same");
    subop::MapCreationHelper helper(ctxt);
    helper.buildBlock(rewriter, [&](mlir::OpBuilder& b) {
        mlir::Value eq = b.create<mlir::arith::CmpIOp>(loc, mlir::arith::CmpIPredicate::eq, helper.access(left, loc), helper.access(right, loc));
        b.create<tuples::ReturnOp>(loc, eq);
    });
    auto mapOp = rewriter.create<subop::MapOp>(loc, tuples::TupleStreamType::get(ctxt), stream, rewriter.getArrayAttr({eqDef}), helper.getColRefs());
    mapOp.getFn().push_back(helper.getMapBlock());
    return rewriter.create<subop::FilterOp>(loc, mapOp.getResult(), subop::FilterSemantic::all_true, rewriter.getArrayAttr({eqRef}));
}
mlir::Value constantNotInGraph(mlir::ConversionPatternRewriter& rewriter, mlir::Location loc, NamedGraph& namedGraph, const std::string& group, const std::string& graph,
    IdentifierTermAttr ident, std::optional<size_t> paramId, tuples::ColumnRefAttr& valueRef) {
    auto* ctxt = rewriter.getContext();
    GraphHelper graphHelper(rewriter, loc);
    mlir::Value graphStream = scanNamedGraph(rewriter, loc, namedGraph, group, graph);
    mlir::Value stream = graphHelper.attachGraph(graphStream, namedGraph, [&](mlir::Value, mlir::Value, mlir::Value) -> mlir::Value {
        auto [keyDef, keyRef] = createColumn(gsubop::IdentifierType::get(ctxt), "path", "outside_key");
        mlir::Value scan = generateTupleStream(rewriter, loc, keyDef, [&](mlir::OpBuilder&) -> mlir::Value {
            return graphHelper.createIdentifier(graph, ident, paramId);
        });
        auto [outsideDef, outsideRef] = createColumn(rewriter.getI1Type(), "path", "outside");
        subop::MapCreationHelper helper(ctxt);
        helper.buildBlock(rewriter, [&](mlir::OpBuilder& b) {
            mlir::Value valid = b.create<gsubop::IdentifierValidOp>(loc, b.getI1Type(), helper.access(keyRef, loc));
            mlir::Value one = b.create<mlir::arith::ConstantIntOp>(loc, 1, b.getI1Type());
            b.create<tuples::ReturnOp>(loc, mlir::Value(b.create<mlir::arith::XOrIOp>(loc, valid, one)));
        });
        auto mapOp = rewriter.create<subop::MapOp>(loc, tuples::TupleStreamType::get(ctxt), scan, rewriter.getArrayAttr({outsideDef}), helper.getColRefs());
        mapOp.getFn().push_back(helper.getMapBlock());
        return rewriter.create<subop::FilterOp>(loc, mapOp.getResult(), subop::FilterSemantic::all_true, rewriter.getArrayAttr({outsideRef}));
    });
    auto [valueDef, ref] = createColumn(variant::VariantType::get(ctxt), "path", "constant_value");
    subop::MapCreationHelper helper(ctxt);
    helper.buildBlock(rewriter, [&](mlir::OpBuilder& b) {
        mlir::Value str = b.create<db::ConstantOp>(loc, db::StringType::get(ctxt), b.getStringAttr(ident.identifier()));
        auto typeId = b.getI32IntegerAttr(gengodb::semantics::xsd::to_int32(gengodb::semantics::xsd::Type::AnyIRI));
        b.create<tuples::ReturnOp>(loc, mlir::Value(b.create<variant::CreateScalarOp>(loc, variant::VariantType::get(ctxt), str, typeId)));
    });
    auto mapOp = rewriter.create<subop::MapOp>(loc, tuples::TupleStreamType::get(ctxt), stream, rewriter.getArrayAttr({valueDef}), helper.getColRefs());
    mapOp.getFn().push_back(helper.getMapBlock());
    valueRef = ref;
    return mapOp.getResult();
}
} // end anonymous namespace

TripleHelper::TripleHelper(mlir::ConversionPatternRewriter& rewriter, NamedGraphMapper& graphs, mlir::Operation* op, mlir::DictionaryAttr triple)
    : GraphPatternHelper(rewriter, graphs, op, mlir::cast<tuples::ColumnRefAttr>(triple.get("graphRef"))),
    sTerm(triple.get("s")), pTerm(triple.get("p")), oTerm(triple.get("o")),
    truthDegrAttr(mlir::dyn_cast_or_null<tuples::ColumnDefAttr>(triple.get("truthDegr"))) {
    for (auto [i, attr] : llvm::enumerate(mlir::cast<mlir::ArrayAttr>(triple.get("paramIds")))) {
        int64_t id = mlir::cast<mlir::IntegerAttr>(attr).getInt();
        if (id >= 0) paramIds[i] = static_cast<size_t>(id);
    }
}
mlir::Value GraphPatternHelper::emitNodeToEdge(mlir::Value stream, AnchorT anchor, EdgeDirection direction, gsubop::EdgeRefType& edgeRefType, tuples::ColumnRefAttr& edgeRef, std::optional<size_t> paramId) {
    gsubop::NodeRefType nodeRefType;
    tuples::ColumnRefAttr nodeRef;
    if (auto* anchorAttr = std::get_if<tuples::ColumnRefAttr>(&anchor)) {
        stream = resolveNode(stream, *anchorAttr, nodeRefType, nodeRef);
    }
    else {
        auto identAttr = std::get<IdentifierTermAttr>(anchor);
        stream = lookupNode(stream, {}, gsubop::IdentifierType::get(ctxt), nodeRefType, nodeRef,
            [&](mlir::OpBuilder&, mlir::Value, mlir::ValueRange) -> mlir::Value {
                return graphHelper.createIdentifier(graph, identAttr, paramId);
            },
            [&](mlir::Value scan, tuples::ColumnRefAttr identRef) { return filterByIdentifier(scan, identRef); });
    }

    auto edgeMember = direction == EdgeDirection::Outgoing ? nodeRefType.getOutgoingMembers().getMembers()[0] : nodeRefType.getIncomingMembers().getMembers()[0];
    auto edgeSetType = memberManager.getType(edgeMember);
    auto [edgesDef, edgesRef] = createColumn(edgeSetType, "edges", direction == EdgeDirection::Outgoing ? "outgoing" : "incoming");
    stream = rewriter.create<subop::GatherOp>(loc, stream, nodeRef, createColumnDefMemberMappingAttr(ctxt, {{edgeMember, edgesDef}}));
    return scanEdges(stream, edgesRef, edgeRefType, edgeRef);
}
mlir::Value GraphPatternHelper::emitEdgeToNode(mlir::Value stream, tuples::ColumnRefAttr edgeRef, Member nodeMember, tuples::ColumnRefAttr& rawRef) {
    auto [rawDef, ref] = createColumn(memberManager.getType(nodeMember), "nodes", "raw");
    rawRef = ref;
    return rewriter.create<subop::GatherOp>(loc, stream, edgeRef, createColumnDefMemberMappingAttr(ctxt, {{nodeMember, rawDef}}));
}
mlir::Value GraphPatternHelper::scanEdges(mlir::Value stream, gsubop::EdgeRefType& edgeRefType, tuples::ColumnRefAttr& edgeRef) {
    auto& graphData = graphs[graphName];
    return scanEdges(stream, columnManager.createRef(graphData.edgeSetColumn), edgeRefType, edgeRef);
}
mlir::Value GraphPatternHelper::scanEdges(mlir::Value stream, tuples::ColumnRefAttr edgesRef, gsubop::EdgeRefType& edgeRefType, tuples::ColumnRefAttr& edgeRefColumnRef) {
    edgeRefType = createEdgeRefType(ctxt, group, graph, useEdgeWeights ? mlir::Float32Type::get(ctxt) : mlir::Type());
    auto [edgeRefColumnDef, resolvedRef] = createColumn(edgeRefType, "edges", "ref");
    edgeRefColumnRef = resolvedRef;
    return graphHelper.attach(stream, {edgesRef}, [&](mlir::Value, mlir::ValueRange args) -> mlir::Value {
        return rewriter.create<gsubop::ScanEdgeSetOp>(loc, args[0], edgeRefColumnDef);
    });
}
mlir::Value GraphPatternHelper::filterByIdentifier(mlir::Value stream, tuples::ColumnRefAttr ref, IdentifierTermAttr ident, std::optional<size_t> paramId) {
    auto identOp = graphHelper.createIdentifier(graph, ident, paramId);
    return rewriter.create<gsubop::FilterByIdentifierOp>(loc, stream, ref, mlir::ValueRange{identOp});
}
mlir::Value GraphPatternHelper::filterByIdentifier(mlir::Value stream, tuples::ColumnRefAttr identRef) {
    subop::MapCreationHelper helper(ctxt);
    auto [validDef, validRef] = createColumn(rewriter.getI1Type(), "idents", "valid");
    helper.buildBlock(rewriter, [&](mlir::OpBuilder& b) {
        mlir::Value identVal = helper.access(identRef, loc);
        mlir::Value valid;
        if (mlir::isa<gsubop::IdentifierType>(identVal.getType())) {
            valid = b.create<gsubop::IdentifierValidOp>(loc, b.getI1Type(), identVal);
        }
        else {
            mlir::Value zero = b.create<mlir::arith::ConstantIntOp>(loc, 0, identVal.getType());
            valid = b.create<mlir::arith::CmpIOp>(loc, mlir::arith::CmpIPredicate::sge, identVal, zero);
        }
        b.create<tuples::ReturnOp>(loc, valid);
    });
    auto mapOp = rewriter.create<subop::MapOp>(loc, tuples::TupleStreamType::get(ctxt), stream, rewriter.getArrayAttr({validDef}), helper.getColRefs());
    mapOp.getFn().push_back(helper.getMapBlock());
    return rewriter.create<subop::FilterOp>(loc, mapOp.getResult(), subop::FilterSemantic::all_true, rewriter.getArrayAttr({validRef}));
}
mlir::Value GraphPatternHelper::wrapNode(mlir::Value stream, tuples::ColumnRefAttr rawRef, tuples::ColumnDefAttr variantDef) {
    subop::MapCreationHelper helper(ctxt);
    helper.buildBlock(rewriter, [&](mlir::OpBuilder& b) {
        mlir::Value rawVal = helper.access(rawRef, loc);
        mlir::Value variantVal = b.create<variant::CreateNodeRefOp>(loc, variant::VariantType::get(ctxt), rawVal);
        b.create<tuples::ReturnOp>(loc, variantVal);
    });
    auto mapOp = rewriter.create<subop::MapOp>(loc, tuples::TupleStreamType::get(ctxt), stream, rewriter.getArrayAttr({variantDef}), helper.getColRefs());
    mapOp.getFn().push_back(helper.getMapBlock());
    return mapOp.getResult();
}
mlir::Value GraphPatternHelper::wrapEdge(mlir::Value stream, tuples::ColumnRefAttr edgeRef, tuples::ColumnDefAttr variantDef) {
    subop::MapCreationHelper helper(ctxt);
    helper.buildBlock(rewriter, [&](mlir::OpBuilder& b) {
        mlir::Value edgeVal = helper.access(edgeRef, loc);
        mlir::Value variantVal = b.create<variant::CreateEdgeRefOp>(loc, variant::VariantType::get(ctxt), edgeVal);
        b.create<tuples::ReturnOp>(loc, variantVal);
    });
    auto mapOp = rewriter.create<subop::MapOp>(loc, tuples::TupleStreamType::get(ctxt), stream, rewriter.getArrayAttr({variantDef}), helper.getColRefs());
    mapOp.getFn().push_back(helper.getMapBlock());
    return mapOp.getResult();
}
mlir::Value GraphPatternHelper::lookupNode(mlir::Value stream, llvm::ArrayRef<tuples::ColumnRefAttr> columns, mlir::Type keyType,
    gsubop::NodeRefType& nodeRefType, tuples::ColumnRefAttr& nodeRef, BuildKeyFn buildKey, RefApplyFn refineScan, RefApplyFn refineLookup) {
        nodeRefType = createNodeRefType(ctxt, group, graph);
        llvm::SmallVector<tuples::ColumnRefAttr> refs{columnManager.createRef(graphs[graphName].nodeSetColumn)};
        refs.append(columns.begin(), columns.end());
        auto [nodeDef, ref] = createColumn(nodeRefType, "nodes", "ref");
        nodeRef = ref;
        return graphHelper.attach(stream, refs, [&](mlir::Value, mlir::ValueRange args) -> mlir::Value {
            mlir::Value nodeSetArg = args[0];
            auto [keyDef, keyRef] = createColumn(keyType, "nodes", "lookup");
            mlir::Value scan = generateTupleStream(rewriter, loc, keyDef, [&](mlir::OpBuilder& b) -> mlir::Value {
                return buildKey(b, nodeSetArg, args.drop_front());
            });
            if (refineScan) scan = refineScan(scan, keyRef);
            mlir::Value result = rewriter.create<subop::LookupOp>(loc, tuples::TupleStreamType::get(ctxt), scan, nodeSetArg, rewriter.getArrayAttr({keyRef}), nodeDef);
            return refineLookup ? refineLookup(result, nodeRef) : result;
    });
}
mlir::Value GraphPatternHelper::lookupEdge(mlir::Value stream, llvm::ArrayRef<tuples::ColumnRefAttr> columns, mlir::Type keyType,
    gsubop::EdgeRefType& edgeRefType, tuples::ColumnRefAttr& edgeRef, BuildKeyFn buildKey, RefApplyFn refineScan, RefApplyFn refineLookup) {
        edgeRefType = createEdgeRefType(ctxt, group, graph, useEdgeWeights ? mlir::Float32Type::get(ctxt) : mlir::Type());
        llvm::SmallVector<tuples::ColumnRefAttr> refs{columnManager.createRef(graphs[graphName].edgeSetColumn)};
        refs.append(columns.begin(), columns.end());
        auto [edgeDef, ref] = createColumn(edgeRefType, "edges", "ref");
        edgeRef = ref;
        return graphHelper.attach(stream, refs, [&](mlir::Value, mlir::ValueRange args) -> mlir::Value {
            mlir::Value edgeSetArg = args[0];
            auto [keyDef, keyRef] = createColumn(keyType, "edges", "lookup");
            mlir::Value scan = generateTupleStream(rewriter, loc, keyDef, [&](mlir::OpBuilder& b) -> mlir::Value {
                return buildKey(b, edgeSetArg, args.drop_front());
            });
            if (refineScan) scan = refineScan(scan, keyRef);
            mlir::Value result = rewriter.create<subop::LookupOp>(loc, tuples::TupleStreamType::get(ctxt), scan, edgeSetArg, rewriter.getArrayAttr({keyRef}), edgeDef);
            return refineLookup ? refineLookup(result, edgeRef) : result;
        });
}
mlir::Value GraphPatternHelper::resolveEdge(mlir::Value stream, tuples::ColumnRefAttr edgeVariantRef, gsubop::EdgeRefType& edgeRefType, tuples::ColumnRefAttr& edgeRef) {
    return lookupEdge(stream, {edgeVariantRef}, rewriter.getI32Type(), edgeRefType, edgeRef,
        [&](mlir::OpBuilder& b, mlir::Value edgeSetArg, mlir::ValueRange args) -> mlir::Value {
            return b.create<variant::ResolveEdgeOp>(loc, b.getI32Type(), edgeSetArg, args[0]);
        },
        [&](mlir::Value scan, tuples::ColumnRefAttr idRef) { 
            return filterByIdentifier(scan, idRef); 
        });
}
mlir::Value GraphPatternHelper::resolveNode(mlir::Value stream, tuples::ColumnRefAttr nodeVariantRef, gsubop::NodeRefType& nodeRefType, tuples::ColumnRefAttr& nodeRef) {
    return lookupNode(stream, {nodeVariantRef}, rewriter.getI32Type(), nodeRefType, nodeRef,
        [&](mlir::OpBuilder& b, mlir::Value nodeSetArg, mlir::ValueRange args) -> mlir::Value {
            return b.create<variant::ResolveNodeOp>(loc, b.getI32Type(), nodeSetArg, args[0]);
        },
        [&](mlir::Value scan, tuples::ColumnRefAttr idRef) { 
            return filterByIdentifier(scan, idRef); 
        });
}
mlir::Value GraphPatternHelper::nodeId(mlir::Value stream, IdentifierTermAttr ident, tuples::ColumnRefAttr& idRef, std::optional<size_t> paramId) {
    gsubop::NodeRefType nodeRefType;
    tuples::ColumnRefAttr nodeRef;
    stream = lookupNode(stream, {}, gsubop::IdentifierType::get(ctxt), nodeRefType, nodeRef,
        [&](mlir::OpBuilder&, mlir::Value, mlir::ValueRange) -> mlir::Value {
            return graphHelper.createIdentifier(graph, ident, paramId);
        },
        [&](mlir::Value scan, tuples::ColumnRefAttr identRef) {
            return filterByIdentifier(scan, identRef);
        });
    return graphHelper.nodeId(stream, nodeRef, nodeRefType, idRef);
}
mlir::Value GraphPatternHelper::lookupNode(mlir::Value stream, tuples::ColumnRefAttr idRef, gsubop::NodeRefType& nodeRefType, tuples::ColumnRefAttr& nodeRef) {
    return lookupNode(stream, {idRef}, rewriter.getI32Type(), nodeRefType, nodeRef,
        [](mlir::OpBuilder&, mlir::Value, mlir::ValueRange args) -> mlir::Value { return args[0]; });
}
mlir::Value GraphPatternHelper::filterByIdentifiers(mlir::Value stream, tuples::ColumnRefAttr edgeRef, llvm::ArrayRef<mlir::Attribute> predicates) {
    llvm::SmallVector<mlir::Value> idents;
    for (auto predicate : predicates) {
        idents.push_back(graphHelper.createIdentifier(graph, mlir::cast<IdentifierTermAttr>(predicate), std::nullopt));
    }
    return rewriter.create<gsubop::FilterByIdentifierOp>(loc, stream, edgeRef, idents);
}
mlir::Value GraphPatternHelper::expand(mlir::Value stream, tuples::ColumnRefAttr nodeIdRef, EdgeDirection direction, gsubop::EdgeRefType& edgeRefType, tuples::ColumnRefAttr& edgeRef) {
    bool outgoing = direction == EdgeDirection::Outgoing;
    gsubop::NodeRefType nodeRefType;
    tuples::ColumnRefAttr nodeRef;
    stream = lookupNode(stream, nodeIdRef, nodeRefType, nodeRef);
    auto edgeMember = outgoing ? nodeRefType.getOutgoingMembers().getMembers()[0] : nodeRefType.getIncomingMembers().getMembers()[0];
    auto [edgesDef, edgesRef] = createColumn(memberManager.getType(edgeMember), "edges", outgoing ? "outgoing" : "incoming");
    stream = rewriter.create<subop::GatherOp>(loc, stream, nodeRef, createColumnDefMemberMappingAttr(ctxt, {{edgeMember, edgesDef}}));
    return scanEdges(stream, edgesRef, edgeRefType, edgeRef);
}
mlir::Value GraphPatternHelper::step(mlir::Value stream, tuples::ColumnRefAttr fromRef, bool outgoing, llvm::ArrayRef<mlir::Attribute> predicates, tuples::ColumnRefAttr& toRef) {
    gsubop::EdgeRefType edgeRefType;
    tuples::ColumnRefAttr edgeRef;
    stream = expand(stream, fromRef, outgoing ? EdgeDirection::Outgoing : EdgeDirection::Incoming, edgeRefType, edgeRef);
    stream = filterByIdentifiers(stream, edgeRef, predicates);
    auto endpointMember = outgoing ? edgeRefType.getToMembers().getMembers()[0] : edgeRefType.getFromMembers().getMembers()[0];
    tuples::ColumnRefAttr rawRef;
    stream = emitEdgeToNode(stream, edgeRef, endpointMember, rawRef);
    return graphHelper.nodeId(stream, rawRef, mlir::cast<gsubop::NodeRefType>(memberManager.getType(endpointMember)), toRef);
}

mlir::Value TripleHelper::lower(mlir::Value stream, std::optional<gpm::TripleSlot> anchor) {
    gsubop::EdgeRefType edgeRefType;
    tuples::ColumnRefAttr edgeRef;
    bool anchorSubject = anchor.has_value() ? *anchor == gpm::TripleSlot::subject : mlir::isa<gpm::IdentifierTermAttr>(sTerm);
    bool anchorObject = anchor.has_value() ? *anchor == gpm::TripleSlot::object : !anchorSubject && mlir::isa<gpm::IdentifierTermAttr>(oTerm);
    if (anchorSubject) {
        stream = emitNodeToEdge(stream, anchorAttr(sTerm), EdgeDirection::Outgoing, edgeRefType, edgeRef, paramIds[0]);
        stream = emitPredicate(stream, edgeRef, paramIds[1]);
        stream = emitTerm(stream, oTerm, edgeRefType.getToMembers().getMembers()[0], edgeRef, paramIds[2]);
    }
    else if (anchorObject) {
        stream = emitNodeToEdge(stream, anchorAttr(oTerm), EdgeDirection::Incoming, edgeRefType, edgeRef, paramIds[2]);
        stream = emitTerm(stream, sTerm, edgeRefType.getFromMembers().getMembers()[0], edgeRef, paramIds[0]);
        stream = emitPredicate(stream, edgeRef, paramIds[1]);
    }
    else {
        stream = scanEdges(stream, edgeRefType, edgeRef);
        stream = emitTerm(stream, sTerm, edgeRefType.getFromMembers().getMembers()[0], edgeRef, paramIds[0]);
        stream = emitPredicate(stream, edgeRef, paramIds[1]);
        stream = emitTerm(stream, oTerm, edgeRefType.getToMembers().getMembers()[0], edgeRef, paramIds[2]);
    }
    if (truthDegrAttr) {
        stream = emitTruthDegree(stream, edgeRefType, edgeRef);
    }
    return stream;
}
mlir::Value TripleHelper::emitTruthDegree(mlir::Value stream, gsubop::EdgeRefType edgeRefType, tuples::ColumnRefAttr edgeRef) {
    auto truthMember = edgeRefType.getPropertyMembers().getMembers()[0];
    assert(mlir::isa<mlir::Float32Type>(memberManager.getType(truthMember)) && "edge ref must expose its payload as truth degree");
    assert(mlir::isa<mlir::Float32Type>(truthDegrAttr.getColumn().type) && "truth degree columns need type f32");
    return rewriter.create<subop::GatherOp>(loc, stream, edgeRef, createColumnDefMemberMappingAttr(ctxt, {{truthMember, truthDegrAttr}}));
}
GraphPatternHelper::AnchorT TripleHelper::anchorAttr(mlir::Attribute term) {
    if (auto identTerm = mlir::dyn_cast<gpm::IdentifierTermAttr>(term))
        return identTerm;
    auto varTerm = mlir::dyn_cast<gpm::VariableTermAttr>(term);
    if (varTerm && varTerm.getProducedBinding()) {
        if (auto it = localTerms.find(&varTerm.getProducedBinding().getColumn()); it != localTerms.end())
            return it->second;
    }
    if (!varTerm || !varTerm.hasBinding())
        assert(false && "anchor lacks binding");
    return varTerm.getBindingReference();
}
mlir::Value TripleHelper::filterVariantsEqual(mlir::Value stream, tuples::ColumnRefAttr left, tuples::ColumnRefAttr right) {
    subop::MapCreationHelper helper(ctxt);
    auto [eqDef, eqRef] = createColumn(rewriter.getI1Type(), "map", "selfeq");
    helper.buildBlock(rewriter, [&](mlir::OpBuilder& b) {
        mlir::Value lhs = helper.access(left, loc);
        mlir::Value rhs = helper.access(right, loc);
        auto cmpType = db::NullableType::get(ctxt, b.getI1Type());
        mlir::Value cmp = b.create<variant::CmpOp>(loc, cmpType, variant::VariantCmpPredicate::eq, lhs, rhs);
        mlir::Value truth = b.create<db::DeriveTruth>(loc, b.getI1Type(), cmp);
        b.create<tuples::ReturnOp>(loc, truth);
    });
    auto mapOp = rewriter.create<subop::MapOp>(loc, tuples::TupleStreamType::get(ctxt), stream, rewriter.getArrayAttr({eqDef}), helper.getColRefs());
    mapOp.getFn().push_back(helper.getMapBlock());
    return rewriter.create<subop::FilterOp>(loc, mapOp.getResult(), subop::FilterSemantic::all_true, rewriter.getArrayAttr({eqRef}));
}
mlir::Value TripleHelper::finish(mlir::Value stream, mlir::Attribute term, tuples::ColumnRefAttr rawRef) {
    const auto* column = &mlir::cast<VariableTermAttr>(term).getProducedBinding().getColumn();
    if (auto it = localTerms.find(column); it != localTerms.end()) {
        auto [tmpDef, tmpRef] = createColumn(variant::VariantType::get(ctxt), "nodes", "tmp");
        stream = wrapNode(stream, rawRef, tmpDef);
        return filterVariantsEqual(stream, tmpRef, it->second);
    }
    auto variantDef = columnManager.createDef(column);
    assert(mlir::isa<variant::VariantType>(variantDef.getColumn().type) && "column type needs to be variant");
    stream = wrapNode(stream, rawRef, variantDef);
    localTerms[column] = columnManager.createRef(column);
    return stream;
}
mlir::Value TripleHelper::emitPredicate(mlir::Value stream, tuples::ColumnRefAttr edgeRef, std::optional<size_t> paramId) {
    if (auto constPred = mlir::dyn_cast<IdentifierTermAttr>(pTerm)) {
        return filterByIdentifier(stream, edgeRef, constPred, paramId);
    }
    gsubop::NodeRefType nodeRefType;
    tuples::ColumnRefAttr rawRef;
    stream = lookupNode(stream, {edgeRef}, gsubop::IdentifierType::get(ctxt), nodeRefType, rawRef,
        [&](mlir::OpBuilder& b, mlir::Value, mlir::ValueRange args) -> mlir::Value {
            return b.create<gsubop::GetIdentifierOp>(loc, gsubop::IdentifierType::get(ctxt), args[0]);
        });
    return finish(stream, pTerm, rawRef);
}
mlir::Value TripleHelper::emitTerm(mlir::Value stream, mlir::Attribute term, Member nodeMember, tuples::ColumnRefAttr edgeRef, std::optional<size_t> paramId) {
    tuples::ColumnRefAttr rawRef;
    stream = emitEdgeToNode(stream, edgeRef, nodeMember, rawRef);
    if (auto constTerm = mlir::dyn_cast<IdentifierTermAttr>(term)) {
        return filterByIdentifier(stream, rawRef, constTerm, paramId);
    }
    return finish(stream, term, rawRef);
}

mlir::Value PathClosureHelper::lower(mlir::Value stream, const PathTerm& startNode, const PathTerm& endNode) {
    assert(!anchors.empty() && "path closure needs at least one anchor");
    auto anchorKey = createMember(ctxt, "path_anchor", rewriter.getI32Type());
    mlir::Value anchorSet;
    mlir::Value frontier = emitFrontier(anchorKey, anchorSet);
    subop::MapType visitedType;
    subop::Member start, node, seen;
    mlir::Value visited = emitVisited(anchorKey, anchorSet, visitedType, start, node, seen);
    visited = emitStep(frontier, visited, visitedType, seen, {[&](mlir::Value stream, tuples::ColumnRefAttr nodeRef, tuples::ColumnRefAttr& reachedRef) {
        return step(stream, nodeRef, forward, predicates, reachedRef);
    }});
    return finish(stream, visited, startNode, endNode, start, node);
}
mlir::Value PathClosureHelper::emitFrontier(Member& anchorKey, mlir::Value& anchors) {
    auto i32Type = rewriter.getI32Type();
    auto tupleStreamType = tuples::TupleStreamType::get(ctxt);
    auto anchorsType = subop::MapType::get(ctxt, createStateMembersAttr(ctxt, {anchorKey}), createStateMembersAttr(ctxt, {}), false);
    anchors = rewriter.create<subop::GenericCreateOp>(loc, anchorsType);
    for (auto [anchorStream, anchorIdRef] : this->anchors) {
        auto [refDef, refRef] = createColumn(subop::LookupEntryRefType::get(ctxt, anchorsType), "path", "anchorref");
        auto insertAnchors = rewriter.create<subop::LookupOrInsertOp>(loc, tupleStreamType, anchorStream, anchors, rewriter.getArrayAttr({anchorIdRef}), refDef);
        insertAnchors.getEqFn().push_back(createI32EqBlock(rewriter, loc, 1));
        insertAnchors.getInitFn().push_back(createInitBlock(rewriter, loc, {}));
    }
    auto f0Start = createMember(ctxt, "path_f0_start", i32Type);
    auto f0Node = createMember(ctxt, "path_f0_node", i32Type);
    auto frontierType = subop::BufferType::get(ctxt, createStateMembersAttr(ctxt, {f0Start, f0Node}));
    mlir::Value frontier = rewriter.create<subop::GenericCreateOp>(loc, frontierType);
    auto [idDef, idRef] = createColumn(i32Type, "path", "anchor_id");
    mlir::Value scan = rewriter.create<subop::ScanOp>(loc, anchors, createColumnDefMemberMappingAttr(ctxt, {{anchorKey, idDef}}));
    rewriter.create<subop::MaterializeOp>(loc, scan, frontier, subop::ColumnRefMemberMappingAttr::get(ctxt, {{f0Start, idRef}, {f0Node, idRef}}));
    return frontier;
}
mlir::Value PathClosureHelper::emitVisited(const Member& anchorKey, mlir::Value anchors, subop::MapType& type, subop::Member& start, subop::Member& node, subop::Member& seen) {
    auto i32Type = rewriter.getI32Type();
    auto i1Type = rewriter.getI1Type();
    auto tupleStreamType = tuples::TupleStreamType::get(ctxt);
    start = createMember(ctxt, "path_v_start", i32Type);
    node = createMember(ctxt, "path_v_node", i32Type);
    seen = createMember(ctxt, "path_v_seen", i1Type);
    type = subop::MapType::get(ctxt, createStateMembersAttr(ctxt, {start, node}), createStateMembersAttr(ctxt, {seen}), false);
    mlir::Value visited = rewriter.create<subop::GenericCreateOp>(loc, type);
    if (zeroLength) {
        auto [idDef, idRef] = createColumn(i32Type, "path", "anchor_self");
        mlir::Value scan = rewriter.create<subop::ScanOp>(loc, anchors, createColumnDefMemberMappingAttr(ctxt, {{anchorKey, idDef}}));
        auto [refDef, refRef] = createColumn(subop::LookupEntryRefType::get(ctxt, type), "path", "selfref");
        auto seed = rewriter.create<subop::LookupOrInsertOp>(loc, tupleStreamType, scan, visited, rewriter.getArrayAttr({idRef, idRef}), refDef);
        seed.getEqFn().push_back(createI32EqBlock(rewriter, loc, 2));
        seed.getInitFn().push_back(createInitBlock(rewriter, loc, {{i1Type, 1}}));
    }
    return visited;
}
mlir::Value PathClosureHelper::emitStep(mlir::Value frontier, mlir::Value visited, subop::MapType type, const subop::Member& seen, llvm::ArrayRef<StepFn> steps) {
    auto i32Type = rewriter.getI32Type();
    auto i1Type = rewriter.getI1Type();
    auto tupleStreamType = tuples::TupleStreamType::get(ctxt);
    auto fStart = createMember(ctxt, "path_f_start", i32Type);
    auto fNode = createMember(ctxt, "path_f_node", i32Type);
    auto frontierType = subop::BufferType::get(ctxt, createStateMembersAttr(ctxt, {fStart, fNode}));
    auto loopOp = rewriter.create<subop::LoopOp>(loc, mlir::TypeRange{frontierType}, mlir::ValueRange{frontier});
    auto* body = new mlir::Block;
    mlir::Value frontierArg = body->addArgument(frontierType, loc);
    loopOp.getBodyRegion().push_back(body);
    {
        mlir::OpBuilder::InsertionGuard guard(rewriter);
        rewriter.setInsertionPointToStart(body);
        auto nStart = createMember(ctxt, "path_n_start", i32Type);
        auto nNode = createMember(ctxt, "path_n_node", i32Type);
        auto nextType = subop::BufferType::get(ctxt, createStateMembersAttr(ctxt, {nStart, nNode}));
        mlir::Value next = rewriter.create<subop::GenericCreateOp>(loc, nextType);
        auto cStart = createMember(ctxt, "path_c_start", i32Type);
        auto cNode = createMember(ctxt, "path_c_node", i32Type);
        auto candType = subop::MapType::get(ctxt, createStateMembersAttr(ctxt, {cStart, cNode}), createStateMembersAttr(ctxt, {}), false);
        mlir::Value cand = rewriter.create<subop::GenericCreateOp>(loc, candType);
        auto goMember = createMember(ctxt, "path_go", i1Type);
        auto goType = subop::SimpleStateType::get(ctxt, createStateMembersAttr(ctxt, {goMember}));
        auto goCreate = rewriter.create<subop::CreateSimpleStateOp>(loc, goType);
        goCreate.getInitFn().push_back(createInitBlock(rewriter, loc, {{i1Type, 0}}));
        mlir::Value go = goCreate.getRes();

        // step (s, n) -p-> (s, m), deduplicated within the iteration
        auto [sDef, sRef] = createColumn(i32Type, "path", "start");
        auto [nDef, nRef] = createColumn(i32Type, "path", "node");
        mlir::Value graphStream = scanNamedGraph(rewriter, loc, getGraph(), group, graph);
        mlir::Value stepStream = graphHelper.attachGraph(graphStream, getGraph(), [&](mlir::Value, mlir::Value, mlir::Value) -> mlir::Value {
            return rewriter.create<subop::ScanOp>(loc, frontierArg, createColumnDefMemberMappingAttr(ctxt, {{fStart, sDef}, {fNode, nDef}}));
        });
        for (auto buildStep : steps) {
            tuples::ColumnRefAttr mRef;
            mlir::Value reached = buildStep(stepStream, nRef, mRef);
            auto [refDef, refRef] = createColumn(subop::LookupEntryRefType::get(ctxt, candType), "path", "candref");
            auto insertCand = rewriter.create<subop::LookupOrInsertOp>(loc, tupleStreamType, reached, cand, rewriter.getArrayAttr({sRef, mRef}), refDef);
            insertCand.getEqFn().push_back(createI32EqBlock(rewriter, loc, 2));
            insertCand.getInitFn().push_back(createInitBlock(rewriter, loc, {}));
        }

        auto [dsDef, dsRef] = createColumn(i32Type, "path", "delta_start");
        auto [dnDef, dnRef] = createColumn(i32Type, "path", "delta_node");
        mlir::Value delta = rewriter.create<subop::ScanOp>(loc, cand, createColumnDefMemberMappingAttr(ctxt, {{cStart, dsDef}, {cNode, dnDef}}));
        auto [visRefDef, visRef] = createColumn(subop::LookupEntryRefType::get(ctxt, type), "path", "visref");
        auto lookupVisited = rewriter.create<subop::LookupOrInsertOp>(loc, tupleStreamType, delta, visited, rewriter.getArrayAttr({dsRef, dnRef}), visRefDef);
        lookupVisited.getEqFn().push_back(createI32EqBlock(rewriter, loc, 2));
        lookupVisited.getInitFn().push_back(createInitBlock(rewriter, loc, {{i1Type, 0}}));
        auto [seenDef, seenRef] = createColumn(i1Type, "path", "seen");
        delta = rewriter.create<subop::GatherOp>(loc, lookupVisited.getRes(), visRef, createColumnDefMemberMappingAttr(ctxt, {{seen, seenDef}}));
        delta = rewriter.create<subop::FilterOp>(loc, delta, subop::FilterSemantic::none_true, rewriter.getArrayAttr({seenRef}));
        auto [trueDef, trueRef] = createColumn(i1Type, "path", "true");
        {
            subop::MapCreationHelper helper(ctxt);
            helper.buildBlock(rewriter, [&](mlir::OpBuilder& b) {
            mlir::Value trueValue = b.create<mlir::arith::ConstantIntOp>(loc, 1, i1Type);
            b.create<tuples::ReturnOp>(loc, trueValue);
            });
            auto mapOp = rewriter.create<subop::MapOp>(loc, tupleStreamType, delta, rewriter.getArrayAttr({trueDef}), helper.getColRefs());
            mapOp.getFn().push_back(helper.getMapBlock());
            delta = mapOp.getResult();
        }
        rewriter.create<subop::ScatterOp>(loc, delta, visRef, subop::ColumnRefMemberMappingAttr::get(ctxt, {{seen, trueRef}}));
        rewriter.create<subop::MaterializeOp>(loc, delta, next, subop::ColumnRefMemberMappingAttr::get(ctxt, {{nStart, dsRef}, {nNode, dnRef}}));

        auto [goRefDef, goRef] = createColumn(subop::EntryRefType::get(ctxt, goType), "path", "goref");
        mlir::Value goStream = rewriter.create<subop::LookupOp>(loc, tupleStreamType, delta, go, rewriter.getArrayAttr({}), goRefDef);
        rewriter.create<subop::ScatterOp>(loc, goStream, goRef, subop::ColumnRefMemberMappingAttr::get(ctxt, {{goMember, trueRef}}));
        rewriter.create<subop::LoopContinueOp>(loc, go, subop::MemberAttr::get(ctxt, goMember), mlir::ValueRange{next});
    }
    return visited;
}
mlir::Value PathClosureHelper::finish(mlir::Value stream, mlir::Value visited, const PathTerm& startNode, const PathTerm& endNode, const Member& start, const Member& node) {
    auto i32Type = rewriter.getI32Type();
    auto tupleStreamType = tuples::TupleStreamType::get(ctxt);
    const PathTerm& anchor = forward ? startNode : endNode;
    const PathTerm& other = forward ? endNode : startNode;
    bool sameVariable = startNode.column && startNode.column == endNode.column;

    getGraph() = inputGraph;
    auto [vsDef, vsRef] = createColumn(i32Type, "path", "visited_start");
    auto [vnDef, vnRef] = createColumn(i32Type, "path", "visited_node");
    mlir::Value out = graphHelper.attachGraph(stream, getGraph(), [&](mlir::Value, mlir::Value, mlir::Value) -> mlir::Value {
        return rewriter.create<subop::ScanOp>(loc, visited, createColumnDefMemberMappingAttr(ctxt, {{start, vsDef}, {node, vnDef}}));
    });
    if (other.ident) {
        // both ends constant: keep the pair iff it ends at the object
        tuples::ColumnRefAttr otherIdRef;
        out = nodeId(out, other.ident, otherIdRef, other.paramId);
        out = filterIdsEqual(rewriter, loc, out, vnRef, otherIdRef);
    }
    if (sameVariable) out = filterIdsEqual(rewriter, loc, out, vsRef, vnRef);
    auto wrapEnd = [&](tuples::ColumnRefAttr idRef, const tuples::Column* column) {
        gsubop::NodeRefType nodeRefType;
        tuples::ColumnRefAttr nodeRef;
        out = lookupNode(out, idRef, nodeRefType, nodeRef);
        out = wrapNode(out, nodeRef, columnManager.createDef(column));
    };
    if (startNode.column) wrapEnd(forward ? vsRef : vnRef, startNode.column);
    if (endNode.column && !sameVariable) wrapEnd(forward ? vnRef : vsRef, endNode.column);

    // p*: a constant end that isn't a node of the graph still reaches itself (zero-length path)
    if (zeroLength && anchor.ident && (!other.ident || other.ident == anchor.ident)) {
        tuples::ColumnRefAttr valueRef;
        mlir::Value outside = constantNotInGraph(rewriter, loc, getGraph(), group, graph, anchor.ident, anchor.paramId, valueRef);
        if (other.column) {
            subop::MapCreationHelper helper(ctxt);
            helper.buildBlock(rewriter, [&](mlir::OpBuilder& b) { b.create<tuples::ReturnOp>(loc, helper.access(valueRef, loc)); });
            auto mapOp = rewriter.create<subop::MapOp>(loc, tupleStreamType, outside, rewriter.getArrayAttr({columnManager.createDef(other.column)}), helper.getColRefs());
            mapOp.getFn().push_back(helper.getMapBlock());
            outside = mapOp.getResult();
        }
        out = rewriter.create<subop::UnionOp>(loc, tupleStreamType, mlir::ValueRange{out, outside});
    }
    return out;
}

void ConciseBoundedDescription::addResource(IdentifierTermAttr ident, std::optional<size_t> paramId) {
    tuples::ColumnRefAttr idRef;
    mlir::Value stream = nodeId(scanNamedGraph(rewriter, loc, getGraph(), group, graph), ident, idRef, paramId);
    addAnchor(stream, idRef);
}
void ConciseBoundedDescription::addResources(mlir::Value solutions, llvm::ArrayRef<tuples::ColumnRefAttr> columns) {
    llvm::SmallVector<Member> members;
    llvm::SmallVector<subop::RefMappingPairT> mapping;
    for (auto column : columns) {
        members.push_back(createMember(ctxt, "cbd_resource", column.getColumn().type));
        mapping.push_back({members.back(), column});
    }
    mlir::Value buffer = rewriter.create<subop::GenericCreateOp>(loc, subop::BufferType::get(ctxt, createStateMembersAttr(ctxt, members)));
    rewriter.create<subop::MaterializeOp>(loc, solutions, buffer, subop::ColumnRefMemberMappingAttr::get(ctxt, mapping));
    for (auto member : members) {
        auto [valueDef, valueRef] = createColumn(memberManager.getType(member), "cbd", "resource");
        auto scanMapping = createColumnDefMemberMappingAttr(ctxt, {{member, valueDef}});
        mlir::Value graphStream = scanNamedGraph(rewriter, loc, getGraph(), group, graph);
        mlir::Value stream = graphHelper.attachGraph(graphStream, getGraph(), [&](mlir::Value, mlir::Value, mlir::Value) -> mlir::Value {
            return rewriter.create<subop::ScanOp>(loc, buffer, scanMapping);
        });
        if (mlir::isa<db::NullableType>(valueRef.getColumn().type)) stream = filterBound(stream, valueRef);
        gsubop::NodeRefType nodeRefType;
        tuples::ColumnRefAttr nodeRef, idRef;
        stream = resolveNode(stream, valueRef, nodeRefType, nodeRef);
        stream = graphHelper.nodeId(stream, nodeRef, nodeRefType, idRef);
        addAnchor(stream, idRef);
    }
}
mlir::Value ConciseBoundedDescription::lower(mlir::Value stream, tuples::ColumnDefAttr subject, tuples::ColumnDefAttr predicate, tuples::ColumnDefAttr object) {
    auto i32Type = rewriter.getI32Type();
    auto anchorKey = createMember(ctxt, "cbd_anchor", i32Type);
    mlir::Value anchorSet;
    mlir::Value frontier = emitFrontier(anchorKey, anchorSet);
    subop::MapType visitedType;
    subop::Member start, node, seen;
    mlir::Value visited = emitVisited(anchorKey, anchorSet, visitedType, start, node, seen);
    auto blankNodes = [&](mlir::Value stream, tuples::ColumnRefAttr nodeRef, tuples::ColumnRefAttr& reachedRef) { return stepToBlankNodes(stream, nodeRef, reachedRef); };
    auto reifications = [&](mlir::Value stream, tuples::ColumnRefAttr nodeRef, tuples::ColumnRefAttr& reachedRef) { return stepToReifications(stream, nodeRef, reachedRef); };
    visited = emitStep(frontier, visited, visitedType, seen, {blankNodes, reifications});

    auto describedKey = createMember(ctxt, "cbd_node", i32Type);
    auto describedType = subop::MapType::get(ctxt, createStateMembersAttr(ctxt, {describedKey}), createStateMembersAttr(ctxt, {}), false);
    mlir::Value described = rewriter.create<subop::GenericCreateOp>(loc, describedType);
    auto [reachedDef, reachedRef] = createColumn(i32Type, "cbd", "reached");
    mlir::Value reached = rewriter.create<subop::ScanOp>(loc, visited, createColumnDefMemberMappingAttr(ctxt, {{node, reachedDef}}));
    auto [refDef, refRef] = createColumn(subop::LookupEntryRefType::get(ctxt, describedType), "cbd", "noderef");
    auto insertNodes = rewriter.create<subop::LookupOrInsertOp>(loc, tuples::TupleStreamType::get(ctxt), reached, described, rewriter.getArrayAttr({reachedRef}), refDef);
    insertNodes.getEqFn().push_back(createI32EqBlock(rewriter, loc, 1));
    insertNodes.getInitFn().push_back(createInitBlock(rewriter, loc, {}));

    getGraph() = inputGraph;
    auto [idDef, idRef] = createColumn(i32Type, "cbd", "node");
    auto scanMapping = createColumnDefMemberMappingAttr(ctxt, {{describedKey, idDef}});
    mlir::Value out = graphHelper.attachGraph(stream, getGraph(), [&](mlir::Value, mlir::Value, mlir::Value) -> mlir::Value {
        return rewriter.create<subop::ScanOp>(loc, described, scanMapping);
    });
    gsubop::EdgeRefType edgeRefType;
    gsubop::NodeRefType nodeRefType;
    tuples::ColumnRefAttr edgeRef, subjectRef, predicateRef, objectRef;
    out = expand(out, idRef, EdgeDirection::Outgoing, edgeRefType, edgeRef);
    out = emitEdgeToNode(out, edgeRef, edgeRefType.getFromMembers().getMembers()[0], subjectRef);
    out = wrapNode(out, subjectRef, subject);
    out = lookupNode(out, {edgeRef}, gsubop::IdentifierType::get(ctxt), nodeRefType, predicateRef,
        [&](mlir::OpBuilder& b, mlir::Value, mlir::ValueRange args) -> mlir::Value {
            return b.create<gsubop::GetIdentifierOp>(loc, gsubop::IdentifierType::get(ctxt), args[0]);
        });
    out = wrapNode(out, predicateRef, predicate);
    out = emitEdgeToNode(out, edgeRef, edgeRefType.getToMembers().getMembers()[0], objectRef);
    return wrapNode(out, objectRef, object);
}
mlir::Value ConciseBoundedDescription::filterBound(mlir::Value stream, tuples::ColumnRefAttr& valueRef) {
    auto [unboundDef, unboundRef] = createColumn(rewriter.getI1Type(), "cbd", "unbound");
    auto [boundDef, boundRef] = createColumn(variant::VariantType::get(ctxt), "cbd", "bound");
    subop::MapCreationHelper helper(ctxt);
    helper.buildBlock(rewriter, [&](mlir::OpBuilder& b) {
        mlir::Value value = helper.access(valueRef, loc);
        mlir::Value unbound = b.create<db::IsNullOp>(loc, value);
        mlir::Value bound = b.create<db::NullableGetVal>(loc, value);
        b.create<tuples::ReturnOp>(loc, mlir::ValueRange{unbound, bound});
    });
    auto mapOp = rewriter.create<subop::MapOp>(loc, tuples::TupleStreamType::get(ctxt), stream, rewriter.getArrayAttr({unboundDef, boundDef}), helper.getColRefs());
    mapOp.getFn().push_back(helper.getMapBlock());
    valueRef = boundRef;
    return rewriter.create<subop::FilterOp>(loc, mapOp.getResult(), subop::FilterSemantic::none_true, rewriter.getArrayAttr({unboundRef}));
}
mlir::Value ConciseBoundedDescription::filterBlankNodes(mlir::Value stream, tuples::ColumnRefAttr nodeRef) {
    auto [blankDef, blankRef] = createColumn(rewriter.getI1Type(), "cbd", "isblank");
    subop::MapCreationHelper helper(ctxt);
    helper.buildBlock(rewriter, [&](mlir::OpBuilder& b) {
        mlir::Value nodeType = b.create<db::RuntimeCall>(loc, b.getI32Type(), "RdfNodeType", mlir::ValueRange{helper.access(nodeRef, loc)}).getRes();
        mlir::Value blankNode = b.create<mlir::arith::ConstantIntOp>(loc, static_cast<int32_t>(rdf4cpp::storage::identifier::RDFNodeType::BNode), b.getI32Type());
        mlir::Value isBlank = b.create<mlir::arith::CmpIOp>(loc, mlir::arith::CmpIPredicate::eq, nodeType, blankNode);
        b.create<tuples::ReturnOp>(loc, isBlank);
    });
    auto mapOp = rewriter.create<subop::MapOp>(loc, tuples::TupleStreamType::get(ctxt), stream, rewriter.getArrayAttr({blankDef}), helper.getColRefs());
    mapOp.getFn().push_back(helper.getMapBlock());
    return rewriter.create<subop::FilterOp>(loc, mapOp.getResult(), subop::FilterSemantic::all_true, rewriter.getArrayAttr({blankRef}));
}
mlir::Value ConciseBoundedDescription::stepToBlankNodes(mlir::Value stream, tuples::ColumnRefAttr nodeRef, tuples::ColumnRefAttr& reachedRef) {
    gsubop::EdgeRefType edgeRefType;
    tuples::ColumnRefAttr edgeRef, objectRef;
    stream = expand(stream, nodeRef, EdgeDirection::Outgoing, edgeRefType, edgeRef);
    auto objectMember = edgeRefType.getToMembers().getMembers()[0];
    stream = emitEdgeToNode(stream, edgeRef, objectMember, objectRef);
    stream = filterBlankNodes(stream, objectRef);
    return graphHelper.nodeId(stream, objectRef, mlir::cast<gsubop::NodeRefType>(memberManager.getType(objectMember)), reachedRef);
}
mlir::Value ConciseBoundedDescription::stepToReifications(mlir::Value stream, tuples::ColumnRefAttr nodeRef, tuples::ColumnRefAttr& reachedRef) {
    auto rdf = [&](llvm::StringRef name) -> mlir::Attribute {
        return IdentifierTermAttr::get(ctxt, rewriter.getStringAttr("http://www.w3.org/1999/02/22-rdf-syntax-ns#" + name));
    };
    tuples::ColumnRefAttr reifiedPredicate, reifiedObject;
    stream = step(stream, nodeRef, false, {rdf("subject")}, reachedRef);
    stream = step(stream, reachedRef, true, {rdf("predicate")}, reifiedPredicate);
    stream = step(stream, reachedRef, true, {rdf("object")}, reifiedObject);

    gsubop::EdgeRefType edgeRefType;
    gsubop::NodeRefType predicateType;
    tuples::ColumnRefAttr edgeRef, objectRef, objectId, predicateRef, predicateId;
    // TODO since we continue to use 'stream' after expanding over all edges, we get quadratic runtimes.
    // Using a hash map would make reification triple scanning linear.
    stream = expand(stream, nodeRef, EdgeDirection::Outgoing, edgeRefType, edgeRef);
    auto objectMember = edgeRefType.getToMembers().getMembers()[0];
    stream = emitEdgeToNode(stream, edgeRef, objectMember, objectRef);
    stream = graphHelper.nodeId(stream, objectRef, mlir::cast<gsubop::NodeRefType>(memberManager.getType(objectMember)), objectId);
    stream = filterIdsEqual(rewriter, loc, stream, objectId, reifiedObject);
    stream = lookupNode(stream, {edgeRef}, gsubop::IdentifierType::get(ctxt), predicateType, predicateRef,
        [&](mlir::OpBuilder& b, mlir::Value, mlir::ValueRange args) -> mlir::Value {
            return b.create<gsubop::GetIdentifierOp>(loc, gsubop::IdentifierType::get(ctxt), args[0]);
        });
    stream = graphHelper.nodeId(stream, predicateRef, predicateType, predicateId);
    return filterIdsEqual(rewriter, loc, stream, predicateId, reifiedPredicate);
}

} // namespace gengodb::compiler::dialect::gpm::lowering