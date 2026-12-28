#include "gengodb/compiler/Conversion/GPMToSubOp/GraphPatternHelper.h"

#include "lingodb/compiler/Dialect/DB/IR/DBOps.h"
#include "lingodb/compiler/Dialect/SubOperator/Utils.h"
#include "gengodb/compiler/Dialect/GraphSubOp/GraphSubOps.h"
#include "lingodb/compiler/Dialect/RelAlg/Transforms/QueryParameters.h"

#include "mlir/Dialect/Arith/IR/Arith.h"

#include <rdf4cpp/storage/identifier/RDFNodeType.hpp>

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

TripleEmitter::TripleEmitter(mlir::ConversionPatternRewriter& rewriter, NamedGraphMapper& graphs, mlir::Operation* op, mlir::DictionaryAttr triple)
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
mlir::Value GraphPatternHelper::lookupPredicate(mlir::Value stream, tuples::ColumnRefAttr edgeRef, tuples::ColumnRefAttr& rawRef) {
    gsubop::NodeRefType nodeRefType;
    return lookupNode(stream, {edgeRef}, gsubop::IdentifierType::get(ctxt), nodeRefType, rawRef,
        [&](mlir::OpBuilder& b, mlir::Value, mlir::ValueRange args) -> mlir::Value {
            return b.create<gsubop::GetIdentifierOp>(loc, gsubop::IdentifierType::get(ctxt), args[0]);
        });
}
mlir::Value GraphPatternHelper::nodeEdges(mlir::Value stream, tuples::ColumnRefAttr nodeIdRef, EdgeDirection direction, gsubop::EdgeRefType& edgeRefType, tuples::ColumnRefAttr& edgeRef) {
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
    stream = nodeEdges(stream, fromRef, outgoing ? EdgeDirection::Outgoing : EdgeDirection::Incoming, edgeRefType, edgeRef);
    stream = filterByIdentifiers(stream, edgeRef, predicates);
    auto endpointMember = outgoing ? edgeRefType.getToMembers().getMembers()[0] : edgeRefType.getFromMembers().getMembers()[0];
    tuples::ColumnRefAttr rawRef;
    stream = emitEdgeToNode(stream, edgeRef, endpointMember, rawRef);
    return graphHelper.nodeId(stream, rawRef, mlir::cast<gsubop::NodeRefType>(memberManager.getType(endpointMember)), toRef);
}

mlir::Value TripleEmitter::lower(mlir::Value stream, std::optional<gpm::TripleSlot> anchor) {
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
mlir::Value TripleEmitter::emitTruthDegree(mlir::Value stream, gsubop::EdgeRefType edgeRefType, tuples::ColumnRefAttr edgeRef) {
    auto truthMember = edgeRefType.getPropertyMembers().getMembers()[0];
    assert(mlir::isa<mlir::Float32Type>(memberManager.getType(truthMember)) && "edge ref must expose its payload as truth degree");
    assert(mlir::isa<mlir::Float32Type>(truthDegrAttr.getColumn().type) && "truth degree columns need type f32");
    return rewriter.create<subop::GatherOp>(loc, stream, edgeRef, createColumnDefMemberMappingAttr(ctxt, {{truthMember, truthDegrAttr}}));
}
GraphPatternHelper::AnchorT TripleEmitter::anchorAttr(mlir::Attribute term) {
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
mlir::Value TripleEmitter::filterVariantsEqual(mlir::Value stream, tuples::ColumnRefAttr left, tuples::ColumnRefAttr right) {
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
mlir::Value TripleEmitter::finish(mlir::Value stream, mlir::Attribute term, tuples::ColumnRefAttr rawRef) {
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
mlir::Value TripleEmitter::emitPredicate(mlir::Value stream, tuples::ColumnRefAttr edgeRef, std::optional<size_t> paramId) {
    if (auto constPred = mlir::dyn_cast<IdentifierTermAttr>(pTerm)) {
        return filterByIdentifier(stream, edgeRef, constPred, paramId);
    }
    tuples::ColumnRefAttr rawRef;
    stream = lookupPredicate(stream, edgeRef, rawRef);
    return finish(stream, pTerm, rawRef);
}
mlir::Value TripleEmitter::emitTerm(mlir::Value stream, mlir::Attribute term, Member nodeMember, tuples::ColumnRefAttr edgeRef, std::optional<size_t> paramId) {
    tuples::ColumnRefAttr rawRef;
    stream = emitEdgeToNode(stream, edgeRef, nodeMember, rawRef);
    if (auto constTerm = mlir::dyn_cast<IdentifierTermAttr>(term)) {
        return filterByIdentifier(stream, rawRef, constTerm, paramId);
    }
    return finish(stream, term, rawRef);
}

subop::Member ClosureEmitter::keyMember(const std::string& state, size_t i) {
    return createMember(ctxt, prefix + "_" + state + "_" + keyNames[i], rewriter.getI32Type());
}
llvm::SmallVector<subop::Member> ClosureEmitter::keyMembers(const std::string& state) {
    llvm::SmallVector<subop::Member> members;
    for (size_t i = 0; i < keyNames.size(); ++i) members.push_back(keyMember(state, i));
    return members;
}
mlir::Value ClosureEmitter::emitFrontier(Member& anchorKey, mlir::Value& anchors) {
    auto i32Type = rewriter.getI32Type();
    auto tupleStreamType = tuples::TupleStreamType::get(ctxt);
    anchorKey = createMember(ctxt, prefix + "_anchor", i32Type);
    auto anchorsType = subop::MapType::get(ctxt, createStateMembersAttr(ctxt, {anchorKey}), createStateMembersAttr(ctxt, {}), false);
    anchors = rewriter.create<subop::GenericCreateOp>(loc, anchorsType);
    for (auto [anchorStream, anchorIdRef] : this->anchors) {
        auto [refDef, refRef] = createColumn(subop::LookupEntryRefType::get(ctxt, anchorsType), prefix, "anchorref");
        auto insertAnchors = rewriter.create<subop::LookupOrInsertOp>(loc, tupleStreamType, anchorStream, anchors, rewriter.getArrayAttr({anchorIdRef}), refDef);
        insertAnchors.getEqFn().push_back(createI32EqBlock(rewriter, loc, 1));
        insertAnchors.getInitFn().push_back(createInitBlock(rewriter, loc, {}));
    }
    auto frontierKeys = keyMembers("f0");
    auto frontierType = subop::BufferType::get(ctxt, createStateMembersAttr(ctxt, frontierKeys));
    mlir::Value frontier = rewriter.create<subop::GenericCreateOp>(loc, frontierType);
    auto [idDef, idRef] = createColumn(i32Type, prefix, "anchor_id");
    mlir::Value scan = rewriter.create<subop::ScanOp>(loc, anchors, createColumnDefMemberMappingAttr(ctxt, {{anchorKey, idDef}}));
    llvm::SmallVector<subop::RefMappingPairT> mapping;
    for (const auto& key : frontierKeys) mapping.push_back({key, idRef});
    rewriter.create<subop::MaterializeOp>(loc, scan, frontier, subop::ColumnRefMemberMappingAttr::get(ctxt, mapping));
    return frontier;
}
ClosureEmitter::VisitedSet ClosureEmitter::emitVisited(const Member& anchorKey, mlir::Value anchors, bool includeAnchors) {
    auto i32Type = rewriter.getI32Type();
    auto i1Type = rewriter.getI1Type();
    VisitedSet visited;
    visited.keys = keyMembers("v");
    visited.seen = createMember(ctxt, prefix + "_v_seen", i1Type);
    visited.type = subop::MapType::get(ctxt, createStateMembersAttr(ctxt, visited.keys), createStateMembersAttr(ctxt, {visited.seen}), false);
    visited.state = rewriter.create<subop::GenericCreateOp>(loc, visited.type);
    if (includeAnchors) {
        auto [idDef, idRef] = createColumn(i32Type, prefix, "anchor_self");
        mlir::Value scan = rewriter.create<subop::ScanOp>(loc, anchors, createColumnDefMemberMappingAttr(ctxt, {{anchorKey, idDef}}));
        auto [refDef, refRef] = createColumn(subop::LookupEntryRefType::get(ctxt, visited.type), prefix, "selfref");
        llvm::SmallVector<mlir::Attribute> keyRefs(keyNames.size(), idRef);
        auto seed = rewriter.create<subop::LookupOrInsertOp>(loc, tuples::TupleStreamType::get(ctxt), scan, visited.state, rewriter.getArrayAttr(keyRefs), refDef);
        seed.getEqFn().push_back(createI32EqBlock(rewriter, loc, keyNames.size()));
        seed.getInitFn().push_back(createInitBlock(rewriter, loc, {{i1Type, 1}}));
    }
    return visited;
}
void ClosureEmitter::emitClosure(mlir::Value frontier, const VisitedSet& visited, StepFn buildStep) {
    const size_t numKeys = keyNames.size();
    auto i32Type = rewriter.getI32Type();
    auto i1Type = rewriter.getI1Type();
    auto tupleStreamType = tuples::TupleStreamType::get(ctxt);
    // one i32 column per key, defined by the members of a state
    auto keyColumns = [&](llvm::ArrayRef<Member> members, const std::string& name, llvm::SmallVector<tuples::ColumnRefAttr>& refs) {
        llvm::SmallVector<subop::DefMappingPairT> mapping;
        for (size_t i = 0; i < numKeys; ++i) {
            auto [def, ref] = createColumn(i32Type, prefix, name + keyNames[i]);
            mapping.push_back({members[i], def});
            refs.push_back(ref);
        }
        return createColumnDefMemberMappingAttr(ctxt, mapping);
    };
    auto asArrayAttr = [&](llvm::ArrayRef<tuples::ColumnRefAttr> refs) {
        return rewriter.getArrayAttr(llvm::SmallVector<mlir::Attribute>(refs.begin(), refs.end()));
    };

    auto frontierKeys = keyMembers("f");
    auto frontierType = subop::BufferType::get(ctxt, createStateMembersAttr(ctxt, frontierKeys));
    auto loopOp = rewriter.create<subop::LoopOp>(loc, mlir::TypeRange{frontierType}, mlir::ValueRange{frontier});
    auto* body = new mlir::Block;
    mlir::Value frontierArg = body->addArgument(frontierType, loc);
    loopOp.getBodyRegion().push_back(body);

    mlir::OpBuilder::InsertionGuard guard(rewriter);
    rewriter.setInsertionPointToStart(body);
    auto nextKeys = keyMembers("n");
    mlir::Value next = rewriter.create<subop::GenericCreateOp>(loc, subop::BufferType::get(ctxt, createStateMembersAttr(ctxt, nextKeys)));
    auto candKeys = keyMembers("c");
    auto candType = subop::MapType::get(ctxt, createStateMembersAttr(ctxt, candKeys), createStateMembersAttr(ctxt, {}), false);
    mlir::Value cand = rewriter.create<subop::GenericCreateOp>(loc, candType);
    auto goMember = createMember(ctxt, prefix + "_go", i1Type);
    auto goType = subop::SimpleStateType::get(ctxt, createStateMembersAttr(ctxt, {goMember}));
    auto goCreate = rewriter.create<subop::CreateSimpleStateOp>(loc, goType);
    goCreate.getInitFn().push_back(createInitBlock(rewriter, loc, {{i1Type, 0}}));
    mlir::Value go = goCreate.getRes();

    // one step from the frontier, deduplicated within the iteration
    llvm::SmallVector<tuples::ColumnRefAttr> currentRefs;
    auto currentMapping = keyColumns(frontierKeys, "", currentRefs);
    mlir::Value graphStream = scanNamedGraph(rewriter, loc, getGraph(), group, graph);
    mlir::Value stepStream = graphHelper.attachGraph(graphStream, getGraph(), [&](mlir::Value, mlir::Value, mlir::Value) -> mlir::Value {
        return rewriter.create<subop::ScanOp>(loc, frontierArg, currentMapping);
    });
    llvm::SmallVector<tuples::ColumnRefAttr> reachedRefs;
    stepStream = buildStep(stepStream, currentRefs, reachedRefs);
    assert(reachedRefs.size() == numKeys && "a step must define every key");
    {
        auto [refDef, refRef] = createColumn(subop::LookupEntryRefType::get(ctxt, candType), prefix, "candref");
        auto insertCand = rewriter.create<subop::LookupOrInsertOp>(loc, tupleStreamType, stepStream, cand, asArrayAttr(reachedRefs), refDef);
        insertCand.getEqFn().push_back(createI32EqBlock(rewriter, loc, numKeys));
        insertCand.getInitFn().push_back(createInitBlock(rewriter, loc, {}));
    }

    llvm::SmallVector<tuples::ColumnRefAttr> deltaRefs;
    auto deltaMapping = keyColumns(candKeys, "delta_", deltaRefs);
    mlir::Value delta = rewriter.create<subop::ScanOp>(loc, cand, deltaMapping);
    auto [visRefDef, visRef] = createColumn(subop::LookupEntryRefType::get(ctxt, visited.type), prefix, "visref");
    auto lookupVisited = rewriter.create<subop::LookupOrInsertOp>(loc, tupleStreamType, delta, visited.state, asArrayAttr(deltaRefs), visRefDef);
    lookupVisited.getEqFn().push_back(createI32EqBlock(rewriter, loc, numKeys));
    lookupVisited.getInitFn().push_back(createInitBlock(rewriter, loc, {{i1Type, 0}}));
    auto [seenDef, seenRef] = createColumn(i1Type, prefix, "seen");
    delta = rewriter.create<subop::GatherOp>(loc, lookupVisited.getRes(), visRef, createColumnDefMemberMappingAttr(ctxt, {{visited.seen, seenDef}}));
    delta = rewriter.create<subop::FilterOp>(loc, delta, subop::FilterSemantic::none_true, rewriter.getArrayAttr({seenRef}));
    auto [trueDef, trueRef] = createColumn(i1Type, prefix, "true");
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
    rewriter.create<subop::ScatterOp>(loc, delta, visRef, subop::ColumnRefMemberMappingAttr::get(ctxt, {{visited.seen, trueRef}}));
    llvm::SmallVector<subop::RefMappingPairT> nextMapping;
    for (size_t i = 0; i < numKeys; ++i) nextMapping.push_back({nextKeys[i], deltaRefs[i]});
    rewriter.create<subop::MaterializeOp>(loc, delta, next, subop::ColumnRefMemberMappingAttr::get(ctxt, nextMapping));

    auto [goRefDef, goRef] = createColumn(subop::EntryRefType::get(ctxt, goType), prefix, "goref");
    mlir::Value goStream = rewriter.create<subop::LookupOp>(loc, tupleStreamType, delta, go, rewriter.getArrayAttr({}), goRefDef);
    rewriter.create<subop::ScatterOp>(loc, goStream, goRef, subop::ColumnRefMemberMappingAttr::get(ctxt, {{goMember, trueRef}}));
    rewriter.create<subop::LoopContinueOp>(loc, go, subop::MemberAttr::get(ctxt, goMember), mlir::ValueRange{next});
}

ClosureEmitter::VisitedSet PathPatternEmitter::emitPaths() {
    Member anchorKey;
    mlir::Value anchorSet;
    mlir::Value frontier = emitFrontier(anchorKey, anchorSet);
    auto visited = emitVisited(anchorKey, anchorSet, zeroLength);
    // (s, n) -p-> (s, m)
    emitClosure(frontier, visited, [&](mlir::Value stream, llvm::ArrayRef<tuples::ColumnRefAttr> keys, llvm::SmallVector<tuples::ColumnRefAttr>& nextKeys) {
        tuples::ColumnRefAttr reachedRef;
        stream = step(stream, keys[1], forward, predicates, reachedRef);
        nextKeys = {keys[0], reachedRef};
        return stream;
    });
    return visited;
}
mlir::Value PathPatternEmitter::finish(mlir::Value stream, const VisitedSet& visited, const PathTerm& startNode, const PathTerm& endNode) {
    auto i32Type = rewriter.getI32Type();
    auto tupleStreamType = tuples::TupleStreamType::get(ctxt);
    const PathTerm& anchor = forward ? startNode : endNode;
    const PathTerm& other = forward ? endNode : startNode;
    bool sameVariable = startNode.column && startNode.column == endNode.column;

    getGraph() = inputGraph;
    auto [vsDef, vsRef] = createColumn(i32Type, "path", "visited_start");
    auto [vnDef, vnRef] = createColumn(i32Type, "path", "visited_node");
    mlir::Value out = graphHelper.attachGraph(stream, getGraph(), [&](mlir::Value, mlir::Value, mlir::Value) -> mlir::Value {
        return rewriter.create<subop::ScanOp>(loc, visited.state, createColumnDefMemberMappingAttr(ctxt, {{visited.keys[0], vsDef}, {visited.keys[1], vnDef}}));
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

mlir::Value CbdEmitter::scanGraph(llvm::function_ref<mlir::Value()> buildInner) {
    getGraph() = inputGraph;
    mlir::Value graphStream = scanNamedGraph(rewriter, loc, getGraph(), group, graph);
    if (!buildInner) return graphStream;
    return graphHelper.attachGraph(graphStream, getGraph(), [&](mlir::Value, mlir::Value, mlir::Value) { return buildInner(); });
}
void CbdEmitter::addResource(IdentifierTermAttr ident, std::optional<size_t> paramId) {
    tuples::ColumnRefAttr idRef;
    mlir::Value stream = nodeId(scanGraph(nullptr), ident, idRef, paramId);
    addAnchor(stream, idRef);
}
void CbdEmitter::addResources(mlir::Value stream, llvm::ArrayRef<tuples::ColumnRefAttr> columns) {
    // resolving a value drops the solutions where it is not a node, so every column needs a scan of its own
    llvm::SmallVector<Member> members;
    llvm::SmallVector<subop::RefMappingPairT> stored;
    for (auto column : columns) {
        members.push_back(createMember(ctxt, "cbd_resource", column.getColumn().type));
        stored.push_back({members.back(), column});
    }
    mlir::Value solutions = rewriter.create<subop::GenericCreateOp>(loc, subop::BufferType::get(ctxt, createStateMembersAttr(ctxt, members)));
    rewriter.create<subop::MaterializeOp>(loc, stream, solutions, subop::ColumnRefMemberMappingAttr::get(ctxt, stored));

    auto variantType = variant::VariantType::get(ctxt);
    for (auto [member, column] : llvm::zip(members, columns)) {
        auto [valueDef, valueRef] = createColumn(column.getColumn().type, "cbd", "resource");
        auto valueMapping = createColumnDefMemberMappingAttr(ctxt, {{member, valueDef}});
        mlir::Value values = scanGraph([&]() -> mlir::Value { return rewriter.create<subop::ScanOp>(loc, solutions, valueMapping); });
        tuples::ColumnRefAttr resourceRef = valueRef;
        if (mlir::isa<db::NullableType>(column.getColumn().type)) {
            auto mapValue = [&](mlir::Value input, tuples::ColumnDefAttr def, llvm::function_ref<mlir::Value(mlir::OpBuilder&, mlir::Value)> fn) {
                subop::MapCreationHelper helper(ctxt);
                helper.buildBlock(rewriter, [&](mlir::OpBuilder& b) { b.create<tuples::ReturnOp>(loc, fn(b, helper.access(resourceRef, loc))); });
                auto mapOp = rewriter.create<subop::MapOp>(loc, tuples::TupleStreamType::get(ctxt), input, rewriter.getArrayAttr({def}), helper.getColRefs());
                mapOp.getFn().push_back(helper.getMapBlock());
                return mapOp.getResult();
            };
            auto [unboundDef, unboundRef] = createColumn(rewriter.getI1Type(), "cbd", "unbound");
            values = mapValue(values, unboundDef, [&](mlir::OpBuilder& b, mlir::Value value) -> mlir::Value { return b.create<db::IsNullOp>(loc, value); });
            values = rewriter.create<subop::FilterOp>(loc, values, subop::FilterSemantic::none_true, rewriter.getArrayAttr({unboundRef}));
            auto [boundDef, boundRef] = createColumn(variantType, "cbd", "bound");
            values = mapValue(values, boundDef, [&](mlir::OpBuilder& b, mlir::Value value) -> mlir::Value { return b.create<db::NullableGetVal>(loc, value); });
            resourceRef = boundRef;
        }
        gsubop::NodeRefType nodeRefType;
        tuples::ColumnRefAttr nodeRef, idRef;
        values = resolveNode(values, resourceRef, nodeRefType, nodeRef);
        values = graphHelper.nodeId(values, nodeRef, nodeRefType, idRef);
        addAnchor(values, idRef);
    }
}
mlir::Value CbdEmitter::filterBlankNodes(mlir::Value stream, tuples::ColumnRefAttr nodeRef) {
    auto [blankDef, blankRef] = createColumn(rewriter.getI1Type(), "cbd", "isblank");
    subop::MapCreationHelper helper(ctxt);
    helper.buildBlock(rewriter, [&](mlir::OpBuilder& b) {
        mlir::Value type = b.create<db::RuntimeCall>(loc, b.getI32Type(), "RdfNodeType", mlir::ValueRange{helper.access(nodeRef, loc)}).getRes();
        mlir::Value blankNode = b.create<mlir::arith::ConstantIntOp>(loc, static_cast<int32_t>(rdf4cpp::storage::identifier::RDFNodeType::BNode), b.getI32Type());
        b.create<tuples::ReturnOp>(loc, mlir::Value(b.create<mlir::arith::CmpIOp>(loc, mlir::arith::CmpIPredicate::eq, type, blankNode)));
    });
    auto mapOp = rewriter.create<subop::MapOp>(loc, tuples::TupleStreamType::get(ctxt), stream, rewriter.getArrayAttr({blankDef}), helper.getColRefs());
    mapOp.getFn().push_back(helper.getMapBlock());
    return rewriter.create<subop::FilterOp>(loc, mapOp.getResult(), subop::FilterSemantic::all_true, rewriter.getArrayAttr({blankRef}));
}
mlir::Value CbdEmitter::emitTriples(tuples::ColumnDefAttr subject, tuples::ColumnDefAttr predicate, tuples::ColumnDefAttr object) {
    Member anchorKey;
    mlir::Value anchorSet;
    mlir::Value frontier = emitFrontier(anchorKey, anchorSet);
    auto visited = emitVisited(anchorKey, anchorSet, true);
    emitClosure(frontier, visited, [&](mlir::Value stream, llvm::ArrayRef<tuples::ColumnRefAttr> keys, llvm::SmallVector<tuples::ColumnRefAttr>& nextKeys) {
        gsubop::EdgeRefType edgeRefType;
        tuples::ColumnRefAttr edgeRef, objectRef, objectIdRef;
        stream = nodeEdges(stream, keys[0], EdgeDirection::Outgoing, edgeRefType, edgeRef);
        auto objectMember = edgeRefType.getToMembers().getMembers()[0];
        stream = emitEdgeToNode(stream, edgeRef, objectMember, objectRef);
        stream = filterBlankNodes(stream, objectRef);
        stream = graphHelper.nodeId(stream, objectRef, mlir::cast<gsubop::NodeRefType>(memberManager.getType(objectMember)), objectIdRef);
        nextKeys = {objectIdRef};
        return stream;
    });

    auto [idDef, idRef] = createColumn(rewriter.getI32Type(), "cbd", "described");
    auto idMapping = createColumnDefMemberMappingAttr(ctxt, {{visited.keys[0], idDef}});
    mlir::Value stream = scanGraph([&]() -> mlir::Value { return rewriter.create<subop::ScanOp>(loc, visited.state, idMapping); });
    gsubop::EdgeRefType edgeRefType;
    tuples::ColumnRefAttr edgeRef, subjectRef, predicateRef, objectRef;
    stream = nodeEdges(stream, idRef, EdgeDirection::Outgoing, edgeRefType, edgeRef);
    stream = wrapNode(emitEdgeToNode(stream, edgeRef, edgeRefType.getFromMembers().getMembers()[0], subjectRef), subjectRef, subject);
    stream = wrapNode(lookupPredicate(stream, edgeRef, predicateRef), predicateRef, predicate);
    return wrapNode(emitEdgeToNode(stream, edgeRef, edgeRefType.getToMembers().getMembers()[0], objectRef), objectRef, object);
}

} // namespace gengodb::compiler::dialect::gpm::lowering