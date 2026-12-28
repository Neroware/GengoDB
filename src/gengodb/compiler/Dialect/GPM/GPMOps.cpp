#include "gengodb/compiler/Dialect/GPM/IR/GPMOps.h"

#include "gengodb/compiler/Dialect/GPM/IR/GPMDialect.h"

#include "lingodb/compiler/Dialect/DB/IR/DBOps.h"
#include "lingodb/compiler/Dialect/TupleStream/TupleStreamOps.h"

#include "mlir/IR/DialectImplementation.h"
#include "mlir/IR/IRMapping.h"
#include "mlir/IR/OpImplementation.h"

#include "llvm/ADT/SmallPtrSet.h"
#include "llvm/ADT/TypeSwitch.h"

using namespace mlir;
using namespace lingodb::compiler::dialect;
using namespace gengodb::compiler::dialect;

namespace {
using namespace lingodb::compiler::dialect;
tuples::ColumnManager& getColumnManager(::mlir::OpAsmParser& parser) {
    return parser.getBuilder().getContext()->getLoadedDialect<tuples::TupleStreamDialect>()->getColumnManager();
}
ParseResult parseBindingType(OpAsmParser& parser, mlir::Type& type) {
    if (succeeded(parser.parseOptionalColon())) return parser.parseType(type);
    type = gpm::VariableBindingType::get(parser.getContext());
    return success();
}
void printBindingType(OpAsmPrinter& p, mlir::Operation* op, mlir::Type type) {
    if (!mlir::isa<gpm::VariableBindingType>(type)) p << " : " << type;
}
ParseResult parseCustRef(OpAsmParser& parser, tuples::ColumnRefAttr& attr) {
    ::mlir::SymbolRefAttr parsedSymbolRefAttr;
    if (parser.parseAttribute(parsedSymbolRefAttr, parser.getBuilder().getType<::mlir::NoneType>())) { return failure(); }
    attr = getColumnManager(parser).createRef(parsedSymbolRefAttr);
    return success();
}
void printCustRef(OpAsmPrinter& p, mlir::Operation* op, tuples::ColumnRefAttr attr) {
    p << attr.getName();
}
ParseResult parseCustRefArr(OpAsmParser& parser, ArrayAttr& attr) {
    ArrayAttr parsedAttr;
    std::vector<Attribute> attributes;
    if (parser.parseAttribute(parsedAttr, parser.getBuilder().getType<::mlir::NoneType>())) {
        return failure();
    }
    for (auto a : parsedAttr) {
        if (mlir::isa<UnitAttr>(a)) {
            attributes.push_back(a);
            continue;
        }
        SymbolRefAttr parsedSymbolRefAttr = mlir::dyn_cast<SymbolRefAttr>(a);
        if (!parsedSymbolRefAttr) return failure();
        tuples::ColumnRefAttr attr = getColumnManager(parser).createRef(parsedSymbolRefAttr);
        attributes.push_back(attr);
    }
    attr = ArrayAttr::get(parser.getBuilder().getContext(), attributes);
    return success();
}

void printCustRefArr(OpAsmPrinter& p, mlir::Operation* op, ArrayAttr arrayAttr) {
    p << "[";
    std::vector<Attribute> attributes;
    bool first = true;
    for (auto a : arrayAttr) {
        if (first) {
            first = false;
        } else {
            p << ",";
        }
        if (auto parsedSymbolRefAttr = mlir::dyn_cast<tuples::ColumnRefAttr>(a)) {
            p << parsedSymbolRefAttr.getName();
        } else {
            p << a;
        }
    }
    p << "]";
}
ParseResult parseBinding(OpAsmParser& parser, mlir::Attribute& result) {
    SymbolRefAttr attrSymbolAttr;
    if (parser.parseAttribute(attrSymbolAttr, parser.getBuilder().getType<::mlir::NoneType>())) { return failure(); }
    std::string attrName(attrSymbolAttr.getLeafReference().getValue());
    if (parser.parseOptionalLParen().succeeded()) {
        DictionaryAttr dictAttr;
        if (parser.parseAttribute(dictAttr)) { return failure(); }
        mlir::ArrayAttr fromExisting;
        if (parser.parseRParen()) { return failure(); }
        if (parser.parseOptionalEqual().succeeded()) {
            if (parseCustRefArr(parser, fromExisting)) {
                return failure();
            }
        }
        auto attr = getColumnManager(parser).createDef(attrSymbolAttr, fromExisting);
        auto propType = mlir::dyn_cast<TypeAttr>(dictAttr.get("type")).getValue();
        attr.getColumn().type = propType;
        result = attr;
        return success();
    }
    result = getColumnManager(parser).createRef(attrSymbolAttr);
    return success();
}
ParseResult parseCustDef(OpAsmParser& parser, tuples::ColumnDefAttr& attr) {
    SymbolRefAttr attrSymbolAttr;
    if (parser.parseAttribute(attrSymbolAttr, parser.getBuilder().getType<::mlir::NoneType>())) { return failure(); }
    std::string attrName(attrSymbolAttr.getLeafReference().getValue());
    if (parser.parseLParen()) { return failure(); }
    DictionaryAttr dictAttr;
    if (parser.parseAttribute(dictAttr)) { return failure(); }
    mlir::ArrayAttr fromExisting;
    if (parser.parseRParen()) { return failure(); }
    if (parser.parseOptionalEqual().succeeded()) {
        if (parseCustRefArr(parser, fromExisting)) {
            return failure();
        }
    }
    parser.getContext()->getOrLoadDialect<tuples::TupleStreamDialect>();
    attr = getColumnManager(parser).createDef(attrSymbolAttr, fromExisting);
    auto propType = mlir::dyn_cast<TypeAttr>(dictAttr.get("type")).getValue();
    attr.getColumn().type = propType;
    return success();
}
void printCustDef(OpAsmPrinter& p, mlir::Operation* op, tuples::ColumnDefAttr attr) {
    p << attr.getName();
    std::vector<mlir::NamedAttribute> relAttrDefProps;
    MLIRContext* context = attr.getContext();
    const tuples::Column& relationalAttribute = attr.getColumn();
    relAttrDefProps.push_back({mlir::StringAttr::get(context, "type"), mlir::TypeAttr::get(relationalAttribute.type)});
    p << "(" << mlir::DictionaryAttr::get(context, relAttrDefProps) << ")";
    Attribute fromExisting = attr.getFromExisting();
    if (fromExisting) {
        ArrayAttr fromExistingArr = mlir::dyn_cast_or_null<ArrayAttr>(fromExisting);
        p << "=";
        printCustRefArr(p, op, fromExistingArr);
    }
}
ParseResult parseCustAttrMapping(OpAsmParser& parser, ArrayAttr& res) {
    if (parser.parseKeyword("mapping") || parser.parseColon() || parser.parseLBrace()) return failure();
    std::vector<mlir::Attribute> mapping;
    while (true) {
        if (!parser.parseOptionalRBrace()) { break; }
        tuples::ColumnDefAttr attrDefAttr;
        if (parseCustDef(parser, attrDefAttr)) {
            return failure();
        }
        mapping.push_back(attrDefAttr);
        if (!parser.parseOptionalComma()) { continue; }
        if (parser.parseRBrace()) { return failure(); }
        break;
    }
    res = mlir::ArrayAttr::get(parser.getBuilder().getContext(), mapping);
    return success();
}
void printCustAttrMapping(OpAsmPrinter& p, mlir::Operation* op, Attribute mapping) {
    p << " mapping: {";
    auto first = true;
    for (auto attr : mlir::cast<ArrayAttr>(mapping)) {
        if (first) {
            first = false;
        } else {
            p << ", ";
        }
        printCustDef(p, op, mlir::cast<tuples::ColumnDefAttr>(attr));
    }
    p << "}";
}
ParseResult parseTerm(OpAsmParser& parser, mlir::Attribute& attr) {
    auto ctxt = parser.getContext();
    if (!parser.parseOptionalKeyword("id")) {
        std::string ident;
        if (parser.parseLBrace() || parser.parseString(&ident) || parser.parseRBrace()) {
            return failure();
        }
        attr = gpm::IdentifierTermAttr::get(ctxt, StringAttr::get(ctxt, ident));
        return success();
    }
    else if (!parser.parseOptionalKeyword("_")) {
        std::string localId;
        if (parser.parseLBrace() || parser.parseString(&localId) || parser.parseRBrace()) {
            return failure();
        }
        attr = gpm::BNodeTermAttr::get(ctxt, StringAttr::get(ctxt, localId));
        return success();
    }
    else if (!parser.parseOptionalQuestion()) {
        if (parser.parseLBrace()) {
            return failure();
        }
        mlir::Attribute binding;
        if (parseBinding(parser, binding)) {
            return failure();
        }
        if (binding && parser.parseRBrace().succeeded()) { 
            attr = gpm::VariableTermAttr::get(ctxt, binding);
            return success();
        }
    }
    return failure();
}
void printTerm(OpAsmPrinter& p, mlir::Operation* op, mlir::Attribute attr) {
    llvm::TypeSwitch<::mlir::Attribute>(attr)
        .Case<gpm::IdentifierTermAttr>([&](auto idTerm) {
            idTerm.print(p);
        })
        .Case<gpm::BNodeTermAttr>([&](auto bnode) {
            bnode.print(p);
        })
        .Case<gpm::VariableTermAttr>([&](auto varTerm) {
            p << "?{";
            if (varTerm.hasBinding()) {
                printCustRef(p, op, varTerm.getBindingReference());
            }
            else {
                printCustDef(p, op, varTerm.getProducedBinding());
            }
            p << "}";
        });
}
void printPredicateTerm(OpAsmPrinter& p, mlir::Operation* op, mlir::Attribute attr) {
    auto list = mlir::dyn_cast<mlir::ArrayAttr>(attr);
    if (!list) {
        printTerm(p, op, attr);
        return;
    }
    p << "[";
    llvm::interleaveComma(list, p, [&](mlir::Attribute term) { printTerm(p, op, term); });
    p << "]";
}
ParseResult parseTermList(OpAsmParser& parser, mlir::ArrayAttr& attr) {
    llvm::SmallVector<mlir::Attribute> terms;
    auto parseElement = [&]() -> ParseResult {
        mlir::Attribute term;
        if (parseTerm(parser, term))
            return failure();
        terms.push_back(term);
        return success();
    };
    if (parser.parseCommaSeparatedList(OpAsmParser::Delimiter::Square, parseElement))
        return failure();
    attr = parser.getBuilder().getArrayAttr(terms);
    return success();
}
void printTermList(OpAsmPrinter& p, mlir::Operation* op, mlir::ArrayAttr list) {
    p << "[";
    llvm::interleaveComma(list, p, [&](mlir::Attribute term) { printTerm(p, op, term); });
    p << "]";
}
ParseResult parseCustRegion(OpAsmParser& parser, Region& result) {
    OpAsmParser::Argument predArgument;
    SmallVector<OpAsmParser::Argument, 4> regionArgs;
    SmallVector<Type, 4> argTypes;
    if (parser.parseLParen()) {
        return failure();
    }
    while (true) {
        Type predArgType;
        if (!parser.parseOptionalRParen()) {
            break;
        }
        if (parser.parseArgument(predArgument) || parser.parseColonType(predArgType)) {
            return failure();
        }
        predArgument.type = predArgType;
        regionArgs.push_back(predArgument);
        if (!parser.parseOptionalComma()) { continue; }
        if (parser.parseRParen()) { return failure(); }
        break;
    }

    if (parser.parseRegion(result, regionArgs)) return failure();
    return success();
}
void printCustRegion(OpAsmPrinter& p, Operation* op, Region& r) {
    p << "(";
    bool first = true;
    for (auto arg : r.front().getArguments()) {
        if (first) {
            first = false;
        } else {
            p << ",";
        }
        p << arg << ": " << arg.getType();
    }
    p << ")";
    p.printRegion(r, false, true);
}
} // namespace

::mlir::LogicalResult gpm::TriplePatternOp::verify() {
    auto isValidTerm = [](mlir::Attribute attr) {
        return mlir::isa<
            IdentifierTermAttr,
            BNodeTermAttr,
            VariableTermAttr
        >(attr);
    };
    if (!isValidTerm(getS())) {
        return emitOpError("subject must be a GPM term attribute");
    }
    if (!isValidTerm(getP())) {
        return emitOpError("predicate must be a GPM term attribute");
    } 
    if (!isValidTerm(getO())) {
        return emitOpError("object must be a GPM term attribute");
    }
    if (mlir::isa<BNodeTermAttr>(getP())) {
        return emitOpError("predicate cannot be a blank node");
    }
    return mlir::success();
}
namespace {
mlir::LogicalResult verifyExpansionTerms(mlir::Operation* op, mlir::Attribute anchorTerm, mlir::Attribute target) {
    auto anchorVar = mlir::dyn_cast<gpm::VariableTermAttr>(anchorTerm);
    if (!(anchorVar && anchorVar.hasBinding()) && !mlir::isa<gpm::IdentifierTermAttr>(anchorTerm)) {
        return op->emitOpError("anchor must be a bound variable reference or an identifier");
    }
    auto targetVar = mlir::dyn_cast<gpm::VariableTermAttr>(target);
    if (!targetVar || targetVar.hasBinding()) {
        return op->emitOpError("target must be a fresh variable definition");
    }
    return mlir::success();
}
} // namespace
::mlir::LogicalResult gpm::NodeExpansionOp::verify() {
    return verifyExpansionTerms(getOperation(), getAnchorTerm(), getTarget());
}
::mlir::LogicalResult gpm::EdgeExpansionOp::verify() {
    return verifyExpansionTerms(getOperation(), getAnchorTerm(), getTarget());
}
::mlir::LogicalResult gpm::PathOp::verify() {
    auto isValidEnd = [](mlir::Attribute term) { return mlir::isa<gpm::VariableTermAttr, gpm::IdentifierTermAttr>(term); };
    if (!isValidEnd(getS())) {
        return emitOpError("subject must be a variable or an identifier");
    }
    if (!isValidEnd(getO())) {
        return emitOpError("object must be a variable or an identifier");
    }
    if (getPredicates().empty()) {
        return emitOpError("step predicate list must not be empty");
    }
    llvm::SmallPtrSet<mlir::Attribute, 4> seen;
    for (auto predicate : getPredicates()) {
        if (!mlir::isa<gpm::IdentifierTermAttr>(predicate)) {
            return emitOpError("step predicates must be identifiers");
        }
        if (!seen.insert(predicate).second) {
            return emitOpError("step predicate list contains duplicates");
        }
    }
    if (getMinLength() != 0 && getMinLength() != 1) {
        return emitOpError("min must be 0 (p*) or 1 (p+)");
    }
    return mlir::success();
}
::mlir::LogicalResult gpm::CbdOp::verify() {
    if (!mlir::isa_and_nonnull<gpm::GraphReferenceType>(getGraphRef().getColumn().type)) {
        return emitOpError("requires a graph column of type !gpm.graph_ref");
    }
    if (getResources().empty()) {
        return emitOpError("requires at least one resource");
    }
    for (auto resource : getResources()) {
        auto variable = mlir::dyn_cast<gpm::VariableTermAttr>(resource);
        if (!(variable && variable.hasBinding()) && !mlir::isa<gpm::IdentifierTermAttr>(resource)) {
            return emitOpError("resources must be bound variable references or identifiers");
        }
    }
    for (auto def : {getSubject(), getPredicate(), getObject()}) {
        if (!mlir::isa_and_nonnull<variant::VariantType>(def.getColumn().type)) {
            return emitOpError("subject, predicate and object must be of type !variant.variant");
        }
    }
    return mlir::success();
}
::mlir::LogicalResult gpm::BasicGraphPatternOp::verify() {
    return gpm::detail::verifyGraphPatternBody(getOperation());
}
::mlir::LogicalResult gpm::OptionalGraphPatternOp::verify() {
    return gpm::detail::verifyGraphPatternBody(getOperation());
}
::mlir::LogicalResult gpm::FuzzyGraphPatternOp::verify() {
    if (getTruthDegrAttr() && getThreshold().has_value()) {
        return emitOpError("requires at most one of 'result' (truth variable) and 'threshold'");
    }
    if (auto threshold = getThreshold(); threshold && !(threshold->convertToFloat() >= 0.0f && threshold->convertToFloat() <= 1.0f)) {
        return emitOpError("threshold must be in [0, 1]");
    }
    if (auto degree = getTruthDegrAttr(); degree && !mlir::isa_and_nonnull<gpm::VariableBindingType>(degree.getColumn().type)) {
        return emitOpError("truth degree column must be of type !gpm.variable_binding");
    }
    return gpm::detail::verifyGraphPatternBody(getOperation());
}
::mlir::LogicalResult gpm::BagOp::verify() {
    return gpm::detail::verifyUnionMapping(getOperation(), getMapping());
}
::mlir::LogicalResult gpm::ExtendOp::verifyRegions() {
    if (!mlir::isa_and_nonnull<gpm::VariableBindingType>(getComputed().getColumn().type)) {
        return emitOpError("computed column must be of type !gpm.variable_binding");
    }
    auto& body = getExpression().front();
    auto returnOp = body.empty() ? tuples::ReturnOp() : mlir::dyn_cast<tuples::ReturnOp>(body.back());
    if (!returnOp || returnOp.getNumOperands() != 1 || !mlir::isa<gpm::VariableBindingType>(returnOp.getOperand(0).getType())) {
        return emitOpError("expression must return a single !gpm.variable_binding");
    }
    return mlir::success();
}
::mlir::LogicalResult gpm::CreateBindingOp::verify() {
    auto type = getResult().getType();
    auto nullable = mlir::dyn_cast<db::NullableType>(type);
    if (!mlir::isa<gpm::VariableBindingType>(type) && !(nullable && mlir::isa<variant::VariantType>(nullable.getType()))) {
        return emitOpError("result must be a !gpm.variable_binding or a !db.nullable<!variant.variant>");
    }
    return mlir::success();
}

#define GET_OP_CLASSES
#include "gengodb/compiler/Dialect/GPM/IR/GPMOps.cpp.inc"