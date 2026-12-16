#ifndef GENGODB_COMPILER_DIALECT_GPM_TRANSFORMS_UNNESTGRAPHPATTERNS_H
#define GENGODB_COMPILER_DIALECT_GPM_TRANSFORMS_UNNESTGRAPHPATTERNS_H

#include "gengodb/compiler/Dialect/GPM/Transforms/PatternTree.h"

#include "mlir/IR/Builders.h"
#include "mlir/IR/Value.h"
#include "mlir/Support/LogicalResult.h"

#include "llvm/ADT/MapVector.h"

namespace gengodb::compiler::dialect::gpm::detail {

using Schema = llvm::MapVector<Variable, const lingodb::compiler::dialect::tuples::Column*>;

struct Relation {
   mlir::Value stream;
   Schema schema;
};

Relation unnestLeaf(mlir::OpBuilder& builder, const Leaf& leaf);
mlir::FailureOr<Relation> unnestUnion(mlir::OpBuilder& builder, const Union& unionPattern);
mlir::FailureOr<Relation> unnestGroup(mlir::OpBuilder& builder, const Group& group);

} // namespace gengodb::compiler::dialect::gpm::detail

#endif // GENGODB_COMPILER_DIALECT_GPM_TRANSFORMS_UNNESTGRAPHPATTERNS_H
