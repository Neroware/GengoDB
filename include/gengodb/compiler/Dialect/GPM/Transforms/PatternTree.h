#ifndef GENGODB_COMPILER_DIALECT_GPM_TRANSFORMS_UNNESTPATTERNTREE_H
#define GENGODB_COMPILER_DIALECT_GPM_TRANSFORMS_UNNESTPATTERNTREE_H

#include "gengodb/compiler/Dialect/GPM/IR/GPMOps.h"
#include "lingodb/compiler/Dialect/TupleStream/Column.h"

#include "mlir/IR/Location.h"
#include "mlir/Support/LogicalResult.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/Support/raw_ostream.h"

#include <variant>
#include <vector>

namespace gengodb::compiler::dialect::gpm::detail {

using Variable = const lingodb::compiler::dialect::tuples::Column*;
using VariableRenaming = llvm::DenseMap<Variable, Variable>;

struct Slot {
   Variable variable = nullptr;
   mlir::Attribute constant;
};

struct Leaf {
   mlir::Operation* op;
   std::vector<Slot> slots;
};

struct Filter {
   mutable gpm::FilterOp op;
};

struct Extend {
   mutable gpm::ExtendOp op;
   Variable target;
};

struct Element;

struct Group {
   mlir::Location loc;
   std::vector<Element> elements;
};

struct Optional {
   mlir::Location loc;
   Group body;
   std::vector<gpm::FilterOp> condition;
};

struct Union {
   mlir::Location loc;
   std::vector<Group> branches;
   std::vector<VariableRenaming> renamings; // one per branch
};

struct Element {
   std::variant<Leaf, Filter, Extend, Group, Optional, Union> node;
};

struct Pattern {
   Group root;
   llvm::DenseSet<Variable> variables;
};

mlir::FailureOr<Pattern> readPattern(mlir::Value root);
void print(const Group& group, llvm::raw_ostream& os, unsigned indent = 0);

} // namespace gengodb::compiler::dialect::gpm::detail

#endif // GENGODB_COMPILER_DIALECT_GPM_TRANSFORMS_UNNESTPATTERNTREE_H
