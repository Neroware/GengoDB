#ifndef GENGODB_COMPILER_DIALECT_GPM_TRANSFORMS_UNNESTGRAPHPATTERNS_H
#define GENGODB_COMPILER_DIALECT_GPM_TRANSFORMS_UNNESTGRAPHPATTERNS_H

#include "gengodb/compiler/Dialect/GPM/Transforms/PatternTree.h"

#include "lingodb/compiler/Dialect/TupleStream/Column.h"
#include "lingodb/compiler/Dialect/DB/IR/DBTypes.h"

#include "mlir/IR/Builders.h"
#include "mlir/IR/Value.h"
#include "mlir/Support/LogicalResult.h"

#include "llvm/ADT/MapVector.h"

namespace gengodb::compiler::dialect::gpm::unnest {
using Column = const lingodb::compiler::dialect::tuples::Column*;
using Schema = llvm::MapVector<Variable, Column>;

namespace truth {
   mlir::Value emitTNorm(mlir::OpBuilder& builder, mlir::Location loc, gpm::TNorm norm, mlir::Value left, mlir::Value right);
   mlir::Value emitHedge(mlir::OpBuilder& builder, mlir::Location loc, gpm::Hedge hedge, mlir::Value degree);
   mlir::Value emitTruthDegree(mlir::OpBuilder& builder, mlir::Location loc, mlir::Value tuple, llvm::ArrayRef<Column> degrees, gpm::TNorm norm);
   mlir::Type getDegreeType(mlir::OpBuilder& builder, bool nullable) {
      mlir::Type f32 = builder.getF32Type();
      return nullable ? static_cast<mlir::Type>(lingodb::compiler::dialect::db::NullableType::get(builder.getContext(), f32)) : f32;
   }
}

struct Relation {
   mlir::Value stream;
   Schema schema;
   llvm::SmallVector<const lingodb::compiler::dialect::tuples::Column*> degrees = {};
};

Relation unnestLeaf(mlir::OpBuilder& builder, const Leaf& leaf, std::optional<gpm::TNorm> fuzzyNorm = std::nullopt);
mlir::FailureOr<Relation> unnestUnion(mlir::OpBuilder& builder, const Union& unionPattern, std::optional<gpm::TNorm> fuzzyNorm = std::nullopt);
mlir::FailureOr<Relation> unnestFuzzy(mlir::OpBuilder& builder, const Fuzzy& fuzzy, std::optional<Relation> input, std::optional<gpm::TNorm> fuzzyNorm = std::nullopt);
mlir::FailureOr<Relation> unnestGroup(mlir::OpBuilder& builder, const Group& group, std::optional<Relation> input = std::nullopt, std::optional<gpm::TNorm> fuzzyNorm = std::nullopt);

} // namespace gengodb::compiler::dialect::gpm::unnest

#endif // GENGODB_COMPILER_DIALECT_GPM_TRANSFORMS_UNNESTGRAPHPATTERNS_H
