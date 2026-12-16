#include "gengodb/compiler/Dialect/GPM/Transforms/Passes.h"

#include "gengodb/compiler/Dialect/GPM/Transforms/PatternTree.h"
#include "gengodb/compiler/Dialect/GPM/IR/GPMDialect.h"
#include "gengodb/compiler/Dialect/GPM/IR/GPMOps.h"
#include "gengodb/compiler/Dialect/GPM/Transforms/BindingColumnTransformer.h"
#include "gengodb/compiler/Dialect/Variant/VariantDialect.h"
#include "gengodb/compiler/Dialect/Variant/VariantOps.h"
#include "lingodb/compiler/Dialect/DB/IR/DBOps.h"
#include "lingodb/compiler/Dialect/RelAlg/IR/RelAlgOps.h"
#include "lingodb/compiler/Dialect/TupleStream/TupleStreamOps.h"

#include "mlir/Dialect/SCF/IR/SCF.h"
#include "mlir/IR/BuiltinOps.h"
#include "mlir/IR/IRMapping.h"
#include "mlir/Pass/Pass.h"

#include "llvm/ADT/MapVector.h"
#include "llvm/ADT/SetVector.h"
#include "llvm/Support/Debug.h"

#include <optional>

#define DEBUG_TYPE "gpm-unnest"

namespace {
using namespace gengodb::compiler::dialect;
using namespace lingodb::compiler::dialect;
using gpm::detail::Variable;
using Column = const tuples::Column*;
using Schema = llvm::MapVector<Variable, Column>;

struct Relation {
   mlir::Value stream;
   Schema schema;
};

template <class... Ts>
struct Overloaded : Ts... {
   using Ts::operator()...;
};

bool isNullable(Column column) {
   return mlir::isa<db::NullableType>(column->type);
}
bool isBindingPlaceholder(mlir::Type type) {
   if (auto nullable = mlir::dyn_cast<db::NullableType>(type)) type = nullable.getType();
   return mlir::isa<gpm::VariableBindingType>(type);
}
bool isPatternOp(mlir::Operation* op) {
   return op && (mlir::isa<gpm::GraphPatternOp>(op) || mlir::isa<gpm::BagOp, gpm::FilterOp, gpm::ExtendOp>(op));
}

class UnnestGraphPatternsPass : public mlir::PassWrapper<UnnestGraphPatternsPass, mlir::OperationPass<mlir::ModuleOp>> {
   virtual llvm::StringRef getArgument() const override { return "gpm-unnest-patterns"; }

   public:
   MLIR_DEFINE_EXPLICIT_INTERNAL_INLINE_TYPE_ID(UnnestGraphPatternsPass)

   void getDependentDialects(mlir::DialectRegistry& registry) const override {
      registry.insert<mlir::scf::SCFDialect, variant::VariantDialect>();
   }

   void runOnOperation() override {

   }
};

} // namespace

std::unique_ptr<mlir::Pass> gpm::createUnnestGraphPatternsPass() { return std::make_unique<UnnestGraphPatternsPass>(); }
