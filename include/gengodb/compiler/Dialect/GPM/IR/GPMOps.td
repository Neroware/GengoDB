#ifndef GENGODB_DIALECT_GPM_IR_GPMOPS
#define GENGODB_DIALECT_GPM_IR_GPMOPS

include "mlir/IR/OpBase.td"
include "mlir/IR/EnumAttr.td"
include "mlir/IR/AttrTypeBase.td"
include "mlir/Interfaces/SideEffectInterfaces.td"
include "mlir/Interfaces/ControlFlowInterfaces.td"
include "mlir/Interfaces/InferTypeOpInterface.td"
include "mlir/IR/SymbolInterfaces.td"
include "lingodb/compiler/Dialect/RelAlg/IR/RelAlgInterfaces.td"
include "gengodb/compiler/Dialect/GPM/IR/GPMBase.td"
include "gengodb/compiler/Dialect/Variant/VariantDialect.td"

include "GPMInterfaces.td"

class GPM_Op<string mnemonic, list<Trait> traits = []> : Op<GPM_Dialect, mnemonic, traits> {
  let hasCustomAssemblyFormat = 1;
}

//===----------------------------------------------------------------------===//
// True relational operators that can appear in a RelAlg syntax tree.
//===----------------------------------------------------------------------===//

class GPM_RelAlgOp<string mnemonic, list<Trait> traits = []> : GPM_Op<"relalg." # mnemonic, traits>;

def TriplePatternOp : GPM_RelAlgOp<"triple_pattern", [Pure,GPMOperator,Operator,UnaryOperator,DeclareOpInterfaceMethods<Parameterizable>]> {
  let summary = "triple pattern";
  let arguments = (ins TupleStream:$rel, ColumnRefAttr:$graphRef, AnyAttr:$s, AnyAttr:$p, AnyAttr:$o, OptionalAttr<ColumnDefAttr>:$truthDegr);
  let results = (outs TupleStream:$res);
  let assemblyFormat = [{  $rel custom<CustRef>($graphRef) `(` custom<Term>($s) `,` custom<Term>($p) `,` custom<Term>($o) `)` attr-dict }];
  let hasVerifier = 1;
  let extraClassDeclaration = [{
    lingodb::compiler::dialect::relalg::ColumnSet getUsedColumns();
    lingodb::compiler::dialect::relalg::ColumnSet getCreatedColumns();
    lingodb::compiler::dialect::relalg::ColumnSet getAvailableColumns(lingodb::compiler::dialect::relalg::AvailabilityCache& cache);
    bool canColumnReach(Operator source, Operator target, const lingodb::compiler::dialect::tuples::Column* column);
    std::optional<size_t> getParamId(TripleSlot slot);
  }];
}

def NodeExpansionOp : GPM_RelAlgOp<"node_expansion", [Pure,GPMOperator,Operator,UnaryOperator,DeclareOpInterfaceMethods<Parameterizable>]> {
  let summary = "graph expansion from node to edge";
  let arguments = (ins TupleStream:$rel, ColumnRefAttr:$graphRef, AnyAttr:$anchorTerm, AnyAttr:$target, GPM_ExpansionDirection:$anchor);
  let results = (outs TupleStream:$res);
  let assemblyFormat = [{  $rel custom<CustRef>($graphRef) `(` custom<Term>($anchorTerm) `->` custom<Term>($target) `)` `anchor` `:` $anchor attr-dict }];
  let hasVerifier = 1;
  let extraClassDeclaration = [{
    lingodb::compiler::dialect::relalg::ColumnSet getUsedColumns();
    lingodb::compiler::dialect::relalg::ColumnSet getCreatedColumns();
    lingodb::compiler::dialect::relalg::ColumnSet getAvailableColumns(lingodb::compiler::dialect::relalg::AvailabilityCache& cache);
    bool canColumnReach(Operator source, Operator target, const lingodb::compiler::dialect::tuples::Column* column);
    std::optional<size_t> getParamId();
  }];
}

def EdgeExpansionOp : GPM_RelAlgOp<"edge_expansion", [Pure,GPMOperator,Operator,UnaryOperator,DeclareOpInterfaceMethods<Parameterizable>]> {
  let summary = "graph expansion from edge to node";
  let arguments = (ins TupleStream:$rel, ColumnRefAttr:$graphRef, AnyAttr:$anchorTerm, AnyAttr:$target, GPM_EdgeEndpoint:$anchor);
  let results = (outs TupleStream:$res);
  let assemblyFormat = [{  $rel custom<CustRef>($graphRef) `(` custom<Term>($anchorTerm) `->` custom<Term>($target) `)` `anchor` `:` $anchor attr-dict }];
  let hasVerifier = 1;
  let extraClassDeclaration = [{
    lingodb::compiler::dialect::relalg::ColumnSet getUsedColumns();
    lingodb::compiler::dialect::relalg::ColumnSet getCreatedColumns();
    lingodb::compiler::dialect::relalg::ColumnSet getAvailableColumns(lingodb::compiler::dialect::relalg::AvailabilityCache& cache);
    bool canColumnReach(Operator source, Operator target, const lingodb::compiler::dialect::tuples::Column* column);
    std::optional<size_t> getParamId();
  }];
}

def NamedGraphOp : GPM_RelAlgOp<"named_graph", [Pure,GPMOperator,Operator]> {
  let summary = "named graph";
  let arguments = (ins ColumnDefAttr:$def);
  let results = (outs TupleStream:$res);
  let assemblyFormat = [{  `column` `:` custom<CustDef>($def) attr-dict }];
  let extraClassDeclaration = [{
    lingodb::compiler::dialect::relalg::ColumnSet getUsedColumns();
    lingodb::compiler::dialect::relalg::ColumnSet getCreatedColumns();
    lingodb::compiler::dialect::relalg::ColumnSet getAvailableColumns(lingodb::compiler::dialect::relalg::AvailabilityCache& cache);
    bool canColumnReach(Operator source, Operator target, const lingodb::compiler::dialect::tuples::Column* column);
  }];
}

def PathOp : GPM_RelAlgOp<"path", [Pure,GPMOperator,Operator,UnaryOperator,DeclareOpInterfaceMethods<Parameterizable>]> {
  let summary = "path expansion";
  let arguments = (ins TupleStream:$rel, ColumnRefAttr:$graphRef, AnyAttr:$s, AnyAttr:$o, ArrayAttr:$predicates, I64Attr:$minLength);
  let results = (outs TupleStream:$res);
  let assemblyFormat = [{  $rel custom<CustRef>($graphRef) `(` custom<Term>($s) `,` custom<Term>($o) `)` `step` `:` custom<TermList>($predicates) `min` `:` $minLength attr-dict }];
  let hasVerifier = 1;
  let extraClassDeclaration = [{
    lingodb::compiler::dialect::relalg::ColumnSet getUsedColumns();
    lingodb::compiler::dialect::relalg::ColumnSet getCreatedColumns();
    lingodb::compiler::dialect::relalg::ColumnSet getAvailableColumns(lingodb::compiler::dialect::relalg::AvailabilityCache& cache);
    bool canColumnReach(Operator source, Operator target, const lingodb::compiler::dialect::tuples::Column* column);
    std::optional<size_t> getParamId(TripleSlot slot);
  }];
}

def CbdOp : GPM_RelAlgOp<"cbd", [Pure,GPMOperator,Operator,UnaryOperator,DeclareOpInterfaceMethods<Parameterizable>]> {
  let summary = "concise bounded description";
  let description = [{
    Describes the given resources (constants, and variables bound by the input solutions) in one graph: all triples whose
    subject is a resource, and recursively all triples whose subject is a blank node that is the object of such a triple.
    The result is a set of triples; reifications are not included.
  }];
  let arguments = (ins TupleStream:$rel, ColumnRefAttr:$graphRef, ArrayAttr:$resources, ColumnDefAttr:$subject, ColumnDefAttr:$predicate, ColumnDefAttr:$object);
  let results = (outs TupleStream:$res);
  let assemblyFormat = [{  $rel custom<CustRef>($graphRef) custom<TermList>($resources) `->` custom<CustDef>($subject) `,` custom<CustDef>($predicate) `,` custom<CustDef>($object) attr-dict }];
  let hasVerifier = 1;
  let extraClassDeclaration = [{
    lingodb::compiler::dialect::relalg::ColumnSet getBoundVariables();
    lingodb::compiler::dialect::relalg::ColumnSet getCreatedVariables();
    lingodb::compiler::dialect::relalg::ColumnSet getUsedVariables();
    lingodb::compiler::dialect::relalg::ColumnSet getAvailableVariables();
    lingodb::compiler::dialect::relalg::ColumnSet getUsedColumns();
    lingodb::compiler::dialect::relalg::ColumnSet getCreatedColumns();
    lingodb::compiler::dialect::relalg::ColumnSet getAvailableColumns(lingodb::compiler::dialect::relalg::AvailabilityCache& cache);
    bool canColumnReach(Operator source, Operator target, const lingodb::compiler::dialect::tuples::Column* column);
    std::optional<size_t> getParamId(size_t resourceIndex);
  }];
}

//===----------------------------------------------------------------------===//
// Graph pattern types
//===----------------------------------------------------------------------===//

def BasicGraphPatternOp : GPM_Op<"basic_graph_pattern", [Pure,GPMOperator,GraphPatternOp,Operator,UnaryOperator]> {
  let summary = "basic graph pattern";
  let arguments = (ins TupleStream:$rel);
  let results = (outs TupleStream:$res);
  let regions = (region SizedRegion<1>:$pattern);
  let assemblyFormat = [{  $rel custom<CustRegion>($pattern) attr-dict  }];
  let extraClassDeclaration = [{
    gengodb::compiler::dialect::gpm::PatternKind getPatternKind() { return gengodb::compiler::dialect::gpm::PatternKind::basic; }
    lingodb::compiler::dialect::relalg::ColumnSet getBoundVariables() { return getUsedVariables(); }
    lingodb::compiler::dialect::relalg::ColumnSet getCreatedVariables();
    lingodb::compiler::dialect::relalg::ColumnSet getUsedVariables();
    lingodb::compiler::dialect::relalg::ColumnSet getUsedColumns();
    lingodb::compiler::dialect::relalg::ColumnSet getCreatedColumns();
    lingodb::compiler::dialect::relalg::ColumnSet getAvailableColumns(lingodb::compiler::dialect::relalg::AvailabilityCache& cache);
    bool canColumnReach(Operator source, Operator target, const lingodb::compiler::dialect::tuples::Column* column);
  }];
  let hasVerifier = 1;
}

def OptionalGraphPatternOp : GPM_Op<"optional_graph_pattern", [Pure,GPMOperator,GraphPatternOp,Operator,UnaryOperator]> {
  let summary = "optional graph pattern (SPARQL OPTIONAL)";
  let arguments = (ins TupleStream:$rel);
  let results = (outs TupleStream:$res);
  let regions = (region SizedRegion<1>:$pattern);
  let assemblyFormat = [{  $rel custom<CustRegion>($pattern) attr-dict  }];
  let extraClassDeclaration = [{
    gengodb::compiler::dialect::gpm::PatternKind getPatternKind() { return gengodb::compiler::dialect::gpm::PatternKind::optional; }
    lingodb::compiler::dialect::relalg::ColumnSet getBoundVariables() { return getUsedVariables(); }
    lingodb::compiler::dialect::relalg::ColumnSet getCreatedVariables();
    lingodb::compiler::dialect::relalg::ColumnSet getUsedVariables();
    lingodb::compiler::dialect::relalg::ColumnSet getUsedColumns();
    lingodb::compiler::dialect::relalg::ColumnSet getCreatedColumns();
    lingodb::compiler::dialect::relalg::ColumnSet getAvailableColumns(lingodb::compiler::dialect::relalg::AvailabilityCache& cache);
    bool canColumnReach(Operator source, Operator target, const lingodb::compiler::dialect::tuples::Column* column);
  }];
  let hasVerifier = 1;
}

def FuzzyGraphPatternOp : GPM_Op<"fuzzy_graph_pattern", [Pure,GPMOperator,GraphPatternOp,Operator,UnaryOperator]> {
  let summary = "fuzzy graph pattern";
  let arguments = (ins TupleStream:$rel, GPM_TNorm:$norm, OptionalAttr<ColumnDefAttr>:$truthDegr, OptionalAttr<F32Attr>:$threshold, OptionalAttr<GPM_Hedge>:$hedge);
  let results = (outs TupleStream:$res);
  let regions = (region SizedRegion<1>:$pattern);
  let assemblyFormat = [{  $rel `norm` `:` $norm custom<CustRegion>($pattern) attr-dict  }];
  let extraClassDeclaration = [{
    gengodb::compiler::dialect::gpm::PatternKind getPatternKind() { return gengodb::compiler::dialect::gpm::PatternKind::fuzzy; }
    lingodb::compiler::dialect::relalg::ColumnSet getBoundVariables() { return getUsedVariables(); }
    lingodb::compiler::dialect::relalg::ColumnSet getCreatedVariables();
    lingodb::compiler::dialect::relalg::ColumnSet getUsedVariables();
    lingodb::compiler::dialect::relalg::ColumnSet getUsedColumns();
    lingodb::compiler::dialect::relalg::ColumnSet getCreatedColumns();
    lingodb::compiler::dialect::relalg::ColumnSet getAvailableColumns(lingodb::compiler::dialect::relalg::AvailabilityCache& cache);
    bool canColumnReach(Operator source, Operator target, const lingodb::compiler::dialect::tuples::Column* column);
  }];
  let hasVerifier = 1;
}

//===----------------------------------------------------------------------===//
// Non-relational basic graph pattern matching operations
//===----------------------------------------------------------------------===//

def BagOp : GPM_Op<"bag", [Pure,GPMOperator]> {
  let summary = "graph pattern binding union bag";
  let arguments = (ins TupleStream:$left, TupleStream:$right, ArrayAttr:$mapping);
  let results = (outs TupleStream:$res);
  let assemblyFormat = [{  $left `,` $right custom<CustAttrMapping>($mapping) attr-dict  }];
  let extraClassDeclaration = [{
    lingodb::compiler::dialect::relalg::ColumnSet getBoundVariables() { return getUsedVariables(); }
    lingodb::compiler::dialect::relalg::ColumnSet getCreatedVariables();
    lingodb::compiler::dialect::relalg::ColumnSet getUsedVariables();
  }];
  let hasVerifier = 1;
}

def FilterOp : GPM_Op<"filter", [Pure,GPMOperator]> {
  let summary = "graph pattern filter";
  let arguments = (ins TupleStream:$rel);
  let results = (outs TupleStream:$res);
  let regions = (region SizedRegion<1>:$predicate);
  let assemblyFormat = [{  $rel custom<CustRegion>($predicate) attr-dict-with-keyword }];
}

def ExtendOp : GPM_Op<"extend", [Pure,GPMOperator]> {
  let summary = "graph pattern extension";
  let arguments = (ins TupleStream:$rel, ColumnDefAttr:$computed);
  let results = (outs TupleStream:$res);
  let regions = (region SizedRegion<1>:$expression);
  let assemblyFormat = [{  $rel `computes` `:` custom<CustDef>($computed) custom<CustRegion>($expression) attr-dict-with-keyword }];
  let extraClassDeclaration = [{
    lingodb::compiler::dialect::relalg::ColumnSet getCreatedVariables();
  }];
  let hasRegionVerifier = 1;
}

def BindingsCompatibleOp : GPM_Op<"bindings_compatible", [Pure,DeclareOpInterfaceMethods<Relalg_CmpOpInterface, ["isBindingCompatiblePred"]>]> {
  let summary = "variable binding compatbility check";
  let arguments = (ins AnyType:$lhs, AnyType:$rhs);
  let results = (outs I1:$result);
  let assemblyFormat = [{ $lhs `:` type($lhs) `,` $rhs `:` type($rhs) attr-dict }];
}

def GetBindingOp : GPM_Op<"get_binding", [Pure]> {
  let summary = "cast binding to variant";
  let arguments = (ins AnyType:$var);
  let results = (outs Variant:$result);
  let assemblyFormat = [{ $var custom<BindingType>(type($var)) `->` type($result) attr-dict }];
}

def CreateBindingOp : GPM_Op<"create_binding", [Pure]> {
  let summary = "cast variant to binding";
  let arguments = (ins Variant:$value);
  let results = (outs AnyType:$result);
  let assemblyFormat = [{ $value `->` type($result) attr-dict }];
  let hasVerifier = 1;
}

#endif // GENGODB_DIALECT_GPM_IR_GPMOPS