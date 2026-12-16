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
mlir::Type getBindingType(mlir::MLIRContext* ctxt, bool nullable) {
   mlir::Type variantType = variant::VariantType::get(ctxt);
   return nullable ? static_cast<mlir::Type>(db::NullableType::get(ctxt, variantType)) : variantType;
}
Relation unit(mlir::OpBuilder& builder, mlir::Location loc) {
   auto& columns = builder.getContext()->getLoadedDialect<tuples::TupleStreamDialect>()->getColumnManager();
   auto unitDef = columns.createDef(columns.getUniqueScope("unit"), "unit");
   unitDef.getColumn().type = builder.getI32Type();
   auto row = builder.getArrayAttr({builder.getI32IntegerAttr(0)});
   mlir::Value stream = builder.create<relalg::ConstRelationOp>(loc, builder.getArrayAttr({unitDef}), builder.getArrayAttr({row}));
   return {stream, {}};
}
Relation orUnit(mlir::OpBuilder& builder, mlir::Location loc, std::optional<Relation> rel) {
   return rel ? std::move(*rel) : unit(builder, loc);
}
Column createColumn(llvm::StringRef scope, llvm::StringRef name, mlir::Type type) {
   auto& columns = type.getContext()->getLoadedDialect<tuples::TupleStreamDialect>()->getColumnManager();
   auto def = columns.createDef(scope, name);
   def.getColumn().type = type;
   return &def.getColumn();
}
void attachJoinKey(mlir::OpBuilder& builder, mlir::Location loc, PredicateOperator joinOp, Column leftColumn, Column rightColumn) {
   auto& columns = builder.getContext()->getLoadedDialect<tuples::TupleStreamDialect>()->getColumnManager();
   auto leftRef = columns.createRef(leftColumn);
   auto rightRef = columns.createRef(rightColumn);
   joinOp.addPredicate([&](mlir::Value tuple, mlir::OpBuilder& predicateBuilder) -> mlir::Value {
      mlir::Value leftValue = predicateBuilder.create<tuples::GetColumnOp>(loc, leftColumn->type, leftRef, tuple);
      mlir::Value rightValue = predicateBuilder.create<tuples::GetColumnOp>(loc, rightColumn->type, rightRef, tuple);
      return predicateBuilder.create<gpm::BindingsCompatibleOp>(loc, predicateBuilder.getI1Type(), leftValue, rightValue);
   });
   auto append = [&](llvm::StringRef name, mlir::Attribute value) {
      llvm::SmallVector<mlir::Attribute> values;
      if (auto existing = joinOp->getAttrOfType<mlir::ArrayAttr>(name)) values.append(existing.begin(), existing.end());
      values.push_back(value);
      joinOp->setAttr(name, builder.getArrayAttr(values));
   };
   append("leftHash", leftRef);
   append("rightHash", rightRef);
   append("nullsEqual", builder.getIntegerAttr(builder.getIntegerType(8), 0));
   append("bindingCompatible", builder.getIntegerAttr(builder.getIntegerType(8), 1));
}
Column mergeColumn(mlir::OpBuilder& builder, Variable variable, Column leftColumn, Column rightColumn, llvm::SmallVectorImpl<mlir::Attribute>& merges) {
   auto& columns = builder.getContext()->getLoadedDialect<tuples::TupleStreamDialect>()->getColumnManager();
   auto sources = builder.getArrayAttr({columns.createRef(leftColumn), columns.createRef(rightColumn)});
   auto def = columns.createDef(columns.getUniqueScope("merge"), columns.getName(variable).second, sources);
   def.getColumn().type = leftColumn->type;
   merges.push_back(def);
   return &def.getColumn();
}
Relation createJoin(mlir::OpBuilder& builder, mlir::Location loc, std::optional<Relation> left, Relation right) {
   if (!left) return right;
   auto joinOp = builder.create<relalg::InnerJoinOp>(loc, tuples::TupleStreamType::get(builder.getContext()), left->stream, right.stream);
   joinOp.initPredicate();
   Relation result{joinOp.getResult(), left->schema};
   llvm::SmallVector<mlir::Attribute> merges;
   for (auto [variable, rightColumn] : right.schema) {
      Column leftColumn = left->schema.lookup(variable);
      if (!leftColumn) {
         result.schema[variable] = rightColumn;
         continue;
      }
      attachJoinKey(builder, loc, joinOp, leftColumn, rightColumn);
      if (isNullable(leftColumn)) result.schema[variable] = mergeColumn(builder, variable, leftColumn, rightColumn, merges);
   }
   if (!merges.empty()) joinOp->setAttr(gpm::kMergedColumnsAttr, builder.getArrayAttr(merges));
   return result;
}
Relation unnestLeaf(mlir::OpBuilder& builder, const gpm::detail::Leaf& leaf) {
   auto loc = leaf.op->getLoc();
   auto ctxt = builder.getContext();
   auto& columns = builder.getContext()->getLoadedDialect<tuples::TupleStreamDialect>()->getColumnManager();
   auto oldGraph = leaf.op->getAttrOfType<tuples::ColumnRefAttr>("graphRef");
   auto graphDef = columns.createDef(columns.getUniqueScope("graphs"), "ref");
   graphDef.getColumn().type = oldGraph.getColumn().type;
   mlir::Value graph = builder.create<gpm::NamedGraphOp>(loc, graphDef);
   auto graphRef = columns.createRef(&graphDef.getColumn());

   Schema schema;
   std::string scope = columns.getUniqueScope("vars");
   llvm::SmallVector<mlir::Attribute, 3> terms;
   for (const auto& slot : leaf.slots) {
      if (!slot.variable) {
         terms.push_back(slot.constant);
         continue;
      }
      auto [it, isNew] = schema.insert({slot.variable, nullptr});
      if (isNew) it->second = createColumn(scope, columns.getName(slot.variable).second, getBindingType(ctxt, false));
      terms.push_back(gpm::VariableTermAttr::get(ctxt, columns.createDef(it->second)));
   }
   mlir::Value stream;
   if (mlir::isa<gpm::TriplePatternOp>(leaf.op)) {
      stream = builder.create<gpm::TriplePatternOp>(loc, tuples::TupleStreamType::get(ctxt), graph, graphRef, terms[0], terms[1], terms[2], tuples::ColumnDefAttr());
   } else {
      auto path = mlir::cast<gpm::PathOp>(leaf.op);
      stream = builder.create<gpm::PathOp>(loc, tuples::TupleStreamType::get(ctxt), graph, graphRef, terms[0], terms[1], path.getPredicates(), path.getMinLengthAttr());
   }
   return {stream, std::move(schema)};
}
mlir::LogicalResult unnestGroup(mlir::OpBuilder& builder, const gpm::detail::Group& group, Relation& res) {
   mlir::LogicalResult succeeded = mlir::success();
   std::optional<Relation> result;
   for (const auto& element : group.elements) {
      std::visit(Overloaded{
         [&](const gpm::detail::Leaf& leaf) { result = createJoin(builder, leaf.op->getLoc(), std::move(result), unnestLeaf(builder, leaf)); },
         [&](const gpm::detail::Group& sub) { },
         [&](const gpm::detail::Union& unionPattern) { },
         [&](const gpm::detail::Optional& optional) { },
         [&](const gpm::detail::Filter& filter) { },
         [&](const gpm::detail::Extend& extend) { },
      },
      element.node);
   }
   result = orUnit(builder, group.loc, std::move(result));
   if (succeeded.succeeded()) {
      res = *result;
      return mlir::success();
   }
   return mlir::failure();
}

mlir::LogicalResult unnest(mlir::Value root) {
   mlir::Operation* rootOp = root.getDefiningOp();
   if (llvm::any_of(root.getUsers(), [](mlir::Operation* user) { return mlir::isa<gpm::GPMDialect>(user->getDialect()); })) {
      return rootOp->emitOpError("result is read both by graph patterns and by relational operators");
   }
   auto pattern = gpm::detail::readPattern(root);
   if (mlir::failed(pattern)) return mlir::failure();

   LLVM_DEBUG({
      llvm::dbgs() << "gpm-unnest-patterns: pattern tree\n";
      gpm::detail::print(pattern->root, llvm::dbgs(), 1);
   });

   mlir::OpBuilder builder(rootOp);
   Relation result;
   if (unnestGroup(builder, pattern->root, result).failed()) 
      return mlir::failure();

   root.replaceAllUsesWith(result.stream);
   // eraseUnusedPatternOps();
   // return rebindReaders(*pattern, result.schema);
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