// gpm-unnest-patterns: lowers the SPARQL algebra emitted by the algebra-based SPARQL frontend
// (sparql_mlir_translator.cpp) to relational algebra.
#include "gengodb/compiler/Dialect/GPM/Transforms/Passes.h"

#include "gengodb/compiler/Dialect/GPM/IR/GPMDialect.h"
#include "gengodb/compiler/Dialect/GPM/IR/GPMOps.h"
#include "gengodb/compiler/Dialect/GPM/Transforms/BindingColumnTransformer.h"
#include "gengodb/compiler/Dialect/Variant/VariantDialect.h"
#include "lingodb/compiler/Dialect/DB/IR/DBDialect.h"
#include "lingodb/compiler/Dialect/DB/IR/DBOps.h"
#include "lingodb/compiler/Dialect/RelAlg/IR/RelAlgOps.h"
#include "lingodb/compiler/Dialect/TupleStream/TupleStreamOps.h"

#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/SCF/IR/SCF.h"
#include "mlir/IR/BuiltinOps.h"
#include "mlir/IR/IRMapping.h"
#include "mlir/Pass/Pass.h"

#include "llvm/ADT/SetVector.h"
#include "llvm/ADT/SmallPtrSet.h"
#include "llvm/ADT/StringMap.h"

namespace {
using namespace gengodb::compiler::dialect;
using namespace lingodb::compiler::dialect;
using ColumnPairs = llvm::SmallVector<std::pair<const tuples::Column*, const tuples::Column*>>;
using ColumnVector = llvm::SetVector<const tuples::Column*>;

constexpr gpm::TripleSlot kTripleSlots[] = {gpm::TripleSlot::subject, gpm::TripleSlot::predicate, gpm::TripleSlot::object};
constexpr gpm::TripleSlot kPathSlots[] = {gpm::TripleSlot::subject, gpm::TripleSlot::object};

bool isLeaf(mlir::Operation* op) {
   return mlir::isa_and_nonnull<gpm::TriplePatternOp, gpm::PathOp>(op);
}
llvm::ArrayRef<gpm::TripleSlot> slotsOf(mlir::Operation* leaf) {
   if (mlir::isa<gpm::PathOp>(leaf)) return kPathSlots;
   return kTripleSlots;
}
mlir::Attribute getSlot(mlir::Operation* leaf, gpm::TripleSlot slot) {
   if (auto path = mlir::dyn_cast<gpm::PathOp>(leaf)) return slot == gpm::TripleSlot::subject ? path.getS() : path.getO();
   auto triple = mlir::cast<gpm::TriplePatternOp>(leaf);
   switch (slot) {
      case gpm::TripleSlot::subject: return triple.getS();
      case gpm::TripleSlot::predicate: return triple.getP();
      default: return triple.getO();
   }
}
void setSlot(mlir::Operation* leaf, gpm::TripleSlot slot, mlir::Attribute term) {
   if (auto path = mlir::dyn_cast<gpm::PathOp>(leaf)) {
      if (slot == gpm::TripleSlot::subject) path.setSAttr(term);
      else path.setOAttr(term);
      return;
   }
   auto triple = mlir::cast<gpm::TriplePatternOp>(leaf);
   switch (slot) {
      case gpm::TripleSlot::subject: triple.setSAttr(term); break;
      case gpm::TripleSlot::predicate: triple.setPAttr(term); break;
      default: triple.setOAttr(term); break;
   }
}
bool isNullable(const tuples::Column* column) {
   return mlir::isa<db::NullableType>(column->type);
}
void collectRefs(mlir::Attribute attr, ColumnVector& result) {
   if (!attr) return;
   if (auto ref = mlir::dyn_cast<tuples::ColumnRefAttr>(attr)) {
      result.insert(&ref.getColumn());
   } else if (auto def = mlir::dyn_cast<tuples::ColumnDefAttr>(attr)) {
      collectRefs(def.getFromExisting(), result);
   } else if (auto varTerm = mlir::dyn_cast<gpm::VariableTermAttr>(attr)) {
      collectRefs(varTerm.getBinding(), result);
   } else if (auto sortSpec = mlir::dyn_cast<relalg::SortSpecificationAttr>(attr)) {
      collectRefs(sortSpec.getAttr(), result);
   } else if (auto arr = mlir::dyn_cast<mlir::ArrayAttr>(attr)) {
      for (auto element : arr) collectRefs(element, result);
   } else if (auto dict = mlir::dyn_cast<mlir::DictionaryAttr>(attr)) {
      for (auto named : dict) collectRefs(named.getValue(), result);
   }
}
void collectSubtreeOps(mlir::Value v, llvm::SmallPtrSetImpl<mlir::Operation*>& ops) {
   auto* op = v.getDefiningOp();
   if (!op || ops.contains(op)) return;
   op->walk([&](mlir::Operation* nested) { ops.insert(nested); });
   for (auto operand : op->getOperands()) {
      if (mlir::isa<tuples::TupleStreamType>(operand.getType())) collectSubtreeOps(operand, ops);
   }
}

class UnnestGraphPatternsPass : public mlir::PassWrapper<UnnestGraphPatternsPass, mlir::OperationPass<mlir::ModuleOp>> {
   virtual llvm::StringRef getArgument() const override { return "gpm-unnest-patterns"; }
   virtual llvm::StringRef getDescription() const override { return "lower the GPM SPARQL algebra to relational algebra"; }

   public:
   MLIR_DEFINE_EXPLICIT_INTERNAL_INLINE_TYPE_ID(UnnestGraphPatternsPass)

   void getDependentDialects(mlir::DialectRegistry& registry) const override {
      registry.insert<mlir::arith::ArithDialect, mlir::scf::SCFDialect, db::DBDialect, variant::VariantDialect>();
   }

   void runOnOperation() override {
      resolveBindingTypes();
      llvm::SmallVector<mlir::Operation*> algebraOps;
      getOperation()->walk<mlir::WalkOrder::PreOrder>([&](mlir::Operation* op) {
         if (mlir::isa<gpm::BasicGraphPatternOp, gpm::JoinOp, gpm::LeftJoinOp, gpm::BagOp, gpm::FilterOp, gpm::ExtendOp, gpm::FuzzyGraphPatternOp>(op)) {
            algebraOps.push_back(op);
            return mlir::isa<gpm::GraphPatternOp>(op) ? mlir::WalkResult::skip() : mlir::WalkResult::advance();
         }
         return mlir::WalkResult::advance();
      });
      for (auto* op : algebraOps) {
         if (mlir::failed(lower(op))) {
            signalPassFailure();
            return;
         }
      }
      eraseDeadNamedGraphs();
   }

   private:
   tuples::ColumnManager& columnManager() {
      return getContext().getLoadedDialect<tuples::TupleStreamDialect>()->getColumnManager();
   }
   mlir::Type streamType() { return tuples::TupleStreamType::get(&getContext()); }
   mlir::Type variantType() { return variant::VariantType::get(&getContext()); }

   static mlir::Type resolvedBindingType(mlir::Type type) {
      auto* ctxt = type.getContext();
      if (mlir::isa<gpm::VariableBindingType>(type)) return variant::VariantType::get(ctxt);
      if (auto nullableType = mlir::dyn_cast<db::NullableType>(type)) {
         if (mlir::isa<gpm::VariableBindingType>(nullableType.getType())) return db::NullableType::get(ctxt, variant::VariantType::get(ctxt));
      }
      return type;
   }
   void resolveBindingTypes() {
      auto resolve = [](tuples::Column& column) {
         if (column.type) column.type = resolvedBindingType(column.type);
      };
      getOperation()->walk([&](mlir::Operation* op) {
         op->getAttrDictionary().walk([&](mlir::Attribute attr) {
            if (auto def = mlir::dyn_cast<tuples::ColumnDefAttr>(attr)) resolve(def.getColumn());
            else if (auto ref = mlir::dyn_cast<tuples::ColumnRefAttr>(attr)) resolve(ref.getColumn());
         });
      });
      getOperation()->walk([&](tuples::GetColumnOp getColumnOp) {
         mlir::Type liveType = getColumnOp.getAttr().getColumn().type;
         if (getColumnOp.getResult().getType() != liveType) getColumnOp.getResult().setType(liveType);
      });
   }

   mlir::LogicalResult lower(mlir::Operation* op) {
      mlir::Value result;
      if (auto bgp = mlir::dyn_cast<gpm::BasicGraphPatternOp>(op)) result = lowerBgp(bgp);
      else if (auto join = mlir::dyn_cast<gpm::JoinOp>(op)) result = lowerJoin(join);
      else if (auto leftJoin = mlir::dyn_cast<gpm::LeftJoinOp>(op)) result = lowerLeftJoin(leftJoin);
      else if (auto bag = mlir::dyn_cast<gpm::BagOp>(op)) result = lowerBag(bag);
      else if (auto filter = mlir::dyn_cast<gpm::FilterOp>(op)) result = lowerFilter(filter);
      else if (auto extend = mlir::dyn_cast<gpm::ExtendOp>(op)) result = lowerExtend(extend);
      else {
         return op->emitOpError("operator not supported in GPM algebra conversion to relational algebra");
      }
      if (!result) return mlir::failure();
      op->getResult(0).replaceAllUsesWith(result);
      op->erase();
      return mlir::success();
   }

   mlir::Value lowerBgp(gpm::BasicGraphPatternOp bgpOp) {
      auto& colMgr = columnManager();
      auto* ctxt = &getContext();
      if (!mlir::isa_and_nonnull<gpm::NamedGraphOp>(bgpOp.getRel().getDefiningOp())) {
         bgpOp.emitOpError("must be evaluated on a gpm.relalg.named_graph");
         return {};
      }
      auto& body = bgpOp.getPattern().front();
      llvm::SmallVector<mlir::Operation*> leaves;
      for (mlir::Value v = body.getTerminator()->getOperand(0); v != body.getArgument(0);) {
         auto* op = v.getDefiningOp();
         if (!isLeaf(op)) {
            (op ? op : bgpOp.getOperation())->emitOpError("a basic graph pattern may only contain a chain of triple patterns and paths");
            return {};
         }
         leaves.push_back(op);
         v = op->getOperand(0);
      }
      if (leaves.empty()) {
         bgpOp.emitOpError("basic graph pattern without triple patterns");
         return {};
      }
      std::reverse(leaves.begin(), leaves.end());

      llvm::StringMap<const tuples::Column*> bnodes;
      relalg::ColumnSet bound;
      mlir::Value accumulator;
      for (auto* leaf : leaves) {
         relalg::ColumnSet definedHere;
         llvm::DenseMap<const tuples::Column*, const tuples::Column*> freshInLeaf;
         ColumnPairs correlated;
         for (auto slot : slotsOf(leaf)) {
            mlir::Attribute term = getSlot(leaf, slot);
            const tuples::Column* reused = nullptr;
            if (auto bnode = mlir::dyn_cast<gpm::BNodeTermAttr>(term)) {
               // blank nodes are variables scoped to their BGP
               auto label = bnode.getLocalId().getValue();
               if (auto it = bnodes.find(label); it != bnodes.end()) {
                  reused = it->second;
               } else {
                  auto def = colMgr.createDef(colMgr.getUniqueScope("bnode"), label);
                  def.getColumn().type = variantType();
                  bnodes[label] = &def.getColumn();
                  definedHere.insert(&def.getColumn());
                  setSlot(leaf, slot, gpm::VariableTermAttr::get(ctxt, def));
                  continue;
               }
            } else if (auto varTerm = mlir::dyn_cast<gpm::VariableTermAttr>(term)) {
               if (auto def = varTerm.getProducedBinding()) {
                  definedHere.insert(&def.getColumn());
                  if (def.getFromExisting()) setSlot(leaf, slot, gpm::VariableTermAttr::get(ctxt, colMgr.createDef(&def.getColumn())));
                  continue;
               }
               reused = &varTerm.getBindingReference().getColumn();
            } else {
               continue;
            }
            if (auto it = freshInLeaf.find(reused); it != freshInLeaf.end()) reused = it->second;
            if (definedHere.contains(reused)) {
               // same-triple reuse, e.g. ?x :p ?x
               setSlot(leaf, slot, gpm::VariableTermAttr::get(ctxt, colMgr.createDef(reused)));
               continue;
            }
            if (!bound.contains(reused)) {
               leaf->emitOpError("references variable ?") << colMgr.getName(reused).second << ", which is not bound by an earlier triple of its basic graph pattern";
               return {};
            }
            // reuse across triples
            auto fresh = colMgr.createDef(colMgr.getUniqueScope("bindings"), colMgr.getName(reused).second);
            fresh.getColumn().type = variantType();
            freshInLeaf[reused] = &fresh.getColumn();
            definedHere.insert(&fresh.getColumn());
            correlated.emplace_back(reused, &fresh.getColumn());
            setSlot(leaf, slot, gpm::VariableTermAttr::get(ctxt, fresh));
         }
         mlir::Value leafStream = isolateLeaf(leaf, bgpOp);
         if (!accumulator) {
            accumulator = leafStream;
         } else {
            mlir::OpBuilder builder(bgpOp);
            auto join = builder.create<relalg::InnerJoinOp>(leaf->getLoc(), streamType(), accumulator, leafStream);
            join.initPredicate();
            addCompatiblePredicate(join, correlated, leaf->getLoc());
            accumulator = join.getResult();
         }
         bound.insert(definedHere);
      }
      return accumulator;
   }
   mlir::Value isolateLeaf(mlir::Operation* leaf, mlir::Operation* insertBefore) {
      auto& colMgr = columnManager();
      auto graphRef = mlir::cast<tuples::ColumnRefAttr>(leaf->getAttr("graphRef"));
      auto freshDef = colMgr.createDef(colMgr.getUniqueScope("graphs"), colMgr.getName(&graphRef.getColumn()).second);
      freshDef.getColumn().type = graphRef.getColumn().type;
      mlir::OpBuilder builder(insertBefore);
      auto namedGraph = builder.create<gpm::NamedGraphOp>(leaf->getLoc(), freshDef);
      leaf->setAttr("graphRef", colMgr.createRef(&freshDef.getColumn()));
      leaf->setOperand(0, namedGraph.getRes());
      leaf->moveBefore(insertBefore);
      return leaf->getResult(0);
   }

   struct MappingEntry {
      tuples::ColumnDefAttr out;
      const tuples::Column* left;
      const tuples::Column* right;
      bool isRename() const { return !isNullable(left) && left->type == out.getColumn().type; }
   };
   llvm::SmallVector<MappingEntry> joinMapping(mlir::ArrayAttr mapping) {
      llvm::SmallVector<MappingEntry> entries;
      for (auto attr : mapping) {
         auto def = mlir::cast<tuples::ColumnDefAttr>(attr);
         auto sides = mlir::cast<mlir::ArrayAttr>(def.getFromExisting());
         MappingEntry entry{def, &mlir::cast<tuples::ColumnRefAttr>(sides[0]).getColumn(), &mlir::cast<tuples::ColumnRefAttr>(sides[1]).getColumn()};
         if (isNullable(entry.left)) widenToNullable(&def.getColumn());
         entries.push_back(entry);
      }
      return entries;
   }
   void widenToNullable(tuples::Column* column) {
      if (isNullable(column)) return;
      column->type = db::NullableType::get(&getContext(), column->type);
      getOperation()->walk([&](tuples::GetColumnOp getColumnOp) {
         if (&getColumnOp.getAttr().getColumn() == column) gpm::BindingColumnTransformer::remapBindingReadType(getColumnOp);
      });
   }
   static ColumnPairs sharedPairs(llvm::ArrayRef<MappingEntry> entries) {
      ColumnPairs pairs;
      for (const auto& entry : entries) pairs.emplace_back(entry.left, entry.right);
      return pairs;
   }

   mlir::Value lowerJoin(gpm::JoinOp joinOp) {
      auto loc = joinOp.getLoc();
      auto entries = joinMapping(joinOp.getMapping());
      mlir::OpBuilder builder(joinOp);
      auto join = builder.create<relalg::InnerJoinOp>(loc, streamType(), joinOp.getLeft(), joinOp.getRight());
      join.initPredicate();
      addCompatiblePredicate(join, sharedPairs(entries), loc);
      gpm::ColumnMapper renames;
      llvm::SmallVector<mlir::Attribute> merged;
      for (const auto& entry : entries) {
         if (entry.isRename()) renames[&entry.out.getColumn()] = entry.left;
         else merged.push_back(mergedDef(entry, entry.right));
      }
      if (!merged.empty()) join->setAttr(gpm::kMergedColumnsAttr, builder.getArrayAttr(merged));
      gpm::BindingColumnTransformer(&getContext()).remapColumnsEverywhere(getOperation(), joinOp, renames);
      return join.getResult();
   }

   mlir::Value lowerLeftJoin(gpm::LeftJoinOp leftJoinOp) {
      auto& colMgr = columnManager();
      auto* ctxt = &getContext();
      auto loc = leftJoinOp.getLoc();
      mlir::Value left = leftJoinOp.getLeft();
      mlir::Value right = leftJoinOp.getRight();
      auto entries = joinMapping(leftJoinOp.getMapping());
      auto rightOp = mlir::dyn_cast_or_null<Operator>(right.getDefiningOp());
      if (!rightOp) {
         leftJoinOp.emitOpError("right input is not a relational operator after lowering");
         return {};
      }

      llvm::SmallPtrSet<mlir::Operation*, 32> rightOps;
      collectSubtreeOps(right, rightOps);
      ColumnVector readAbove;
      getOperation()->walk([&](mlir::Operation* op) {
         if (rightOps.contains(op) || op == leftJoinOp.getOperation() || leftJoinOp->isProperAncestor(op)) return;
         collectRefs(op->getAttrDictionary(), readAbove);
      });
      relalg::AvailabilityCache cache;
      auto rightColumns = rightOp.getAvailableColumns(cache);
      ColumnVector padded;
      for (const auto* column : readAbove) {
         if (rightColumns.contains(column)) padded.insert(column);
      }
      for (const auto& entry : entries) {
         if (!entry.isRename()) padded.insert(entry.right);
      }
      auto scope = colMgr.getUniqueScope("outerjoin");
      gpm::ColumnMapper paddedOf;
      llvm::SmallVector<mlir::Attribute> paddingMapping;
      for (const auto* column : padded) {
         auto def = colMgr.createDef(scope, colMgr.getName(column).second, mlir::ArrayAttr::get(ctxt, {colMgr.createRef(column)}));
         def.getColumn().type = isNullable(column) ? column->type : db::NullableType::get(ctxt, column->type);
         paddingMapping.push_back(def);
         paddedOf[column] = &def.getColumn();
      }

      mlir::OpBuilder builder(leftJoinOp);
      auto join = builder.create<relalg::OuterJoinOp>(loc, streamType(), left, right, builder.getArrayAttr(paddingMapping));
      join.initPredicate();
      addCompatiblePredicate(join, sharedPairs(entries), loc);
      if (!leftJoinOp.getPredicate().empty()) addFilterPredicate(join, leftJoinOp.getPredicate(), entries);

      gpm::ColumnMapper renames;
      llvm::SmallVector<mlir::Attribute> merged;
      for (const auto& entry : entries) {
         if (entry.isRename()) renames[&entry.out.getColumn()] = entry.left;
         else merged.push_back(mergedDef(entry, paddedOf.lookup(entry.right)));
      }
      if (!merged.empty()) join->setAttr(gpm::kMergedColumnsAttr, builder.getArrayAttr(merged));

      gpm::BindingColumnTransformer transformer(ctxt);
      llvm::SmallPtrSet<mlir::Operation*, 32> keepOriginal = rightOps;
      join->walk([&](mlir::Operation* op) { keepOriginal.insert(op); });
      transformer.remapColumnsEverywhere(getOperation(), leftJoinOp, paddedOf, &keepOriginal);
      transformer.remapColumnsEverywhere(getOperation(), leftJoinOp, renames);
      return join.getResult();
   }

   void addFilterPredicate(relalg::OuterJoinOp join, mlir::Region& filter, llvm::ArrayRef<MappingEntry> entries) {
      auto& block = filter.front();
      llvm::SmallVector<tuples::GetColumnOp> mergedReads;
      block.walk([&](tuples::GetColumnOp getColumnOp) {
         for (const auto& entry : entries) {
            if (&getColumnOp.getAttr().getColumn() == &entry.out.getColumn()) mergedReads.push_back(getColumnOp);
         }
      });
      for (auto getColumnOp : mergedReads) {
         const auto& entry = *llvm::find_if(entries, [&](const MappingEntry& e) { return &getColumnOp.getAttr().getColumn() == &e.out.getColumn(); });
         mlir::OpBuilder builder(getColumnOp);
         mlir::Value value = mergedValue(builder, getColumnOp.getLoc(), getColumnOp.getTuple(), entry);
         getColumnOp.getResult().replaceAllUsesWith(value);
         getColumnOp->erase();
      }
      join.addPredicate([&](mlir::Value tuple, mlir::OpBuilder& builder) -> mlir::Value {
         mlir::IRMapping mapping;
         mapping.map(block.getArgument(0), tuple);
         for (auto& op : block.without_terminator()) builder.clone(op, mapping);
         return mapping.lookup(block.getTerminator()->getOperand(0));
      });
   }
   mlir::Value mergedValue(mlir::OpBuilder& builder, mlir::Location loc, mlir::Value tuple, const MappingEntry& entry) {
      auto& colMgr = columnManager();
      mlir::Type outType = entry.out.getColumn().type;
      mlir::Value left = builder.create<tuples::GetColumnOp>(loc, entry.left->type, colMgr.createRef(entry.left), tuple);
      if (!isNullable(entry.left)) {
         return left.getType() == outType ? left : builder.create<db::AsNullableOp>(loc, outType, left).getResult();
      }
      mlir::Value right = builder.create<tuples::GetColumnOp>(loc, entry.right->type, colMgr.createRef(entry.right), tuple);
      if (right.getType() != outType) right = builder.create<db::AsNullableOp>(loc, outType, right);
      mlir::Value leftIsNull = builder.create<db::IsNullOp>(loc, left);
      auto ifOp = builder.create<mlir::scf::IfOp>(
         loc, leftIsNull,
         [&](mlir::OpBuilder& b, mlir::Location l) { b.create<mlir::scf::YieldOp>(l, right); },
         [&](mlir::OpBuilder& b, mlir::Location l) { b.create<mlir::scf::YieldOp>(l, left); });
      return ifOp.getResult(0);
   }
   tuples::ColumnDefAttr mergedDef(const MappingEntry& entry, const tuples::Column* rightOutput) {
      auto& colMgr = columnManager();
      auto sources = mlir::ArrayAttr::get(&getContext(), {colMgr.createRef(entry.left), colMgr.createRef(rightOutput)});
      return colMgr.createDef(&entry.out.getColumn(), sources);
   }

   void addCompatiblePredicate(PredicateOperator join, const ColumnPairs& pairs, mlir::Location loc) {
      if (pairs.empty()) return;
      auto& colMgr = columnManager();
      llvm::SmallVector<mlir::Attribute> leftHash, rightHash;
      for (auto [leftCol, rightCol] : pairs) {
         auto leftRef = colMgr.createRef(leftCol);
         auto rightRef = colMgr.createRef(rightCol);
         join.addPredicate([&](mlir::Value tuple, mlir::OpBuilder& builder) -> mlir::Value {
            mlir::Value lhs = builder.create<tuples::GetColumnOp>(loc, leftCol->type, leftRef, tuple);
            mlir::Value rhs = builder.create<tuples::GetColumnOp>(loc, rightCol->type, rightRef, tuple);
            return builder.create<gpm::BindingsCompatibleOp>(loc, builder.getI1Type(), lhs, rhs);
         });
         leftHash.push_back(leftRef);
         rightHash.push_back(rightRef);
      }
      auto* ctxt = &getContext();
      auto append = [&](llvm::StringRef name, llvm::ArrayRef<mlir::Attribute> added) {
         llvm::SmallVector<mlir::Attribute> values;
         if (auto existing = join->getAttrOfType<mlir::ArrayAttr>(name)) values.append(existing.begin(), existing.end());
         values.append(added.begin(), added.end());
         join->setAttr(name, mlir::ArrayAttr::get(ctxt, values));
      };
      auto flags = [&](int64_t value) {
         return llvm::SmallVector<mlir::Attribute>(leftHash.size(), mlir::IntegerAttr::get(mlir::IntegerType::get(ctxt, 8), value));
      };
      // select join implementation in optimizer
      append("leftHash", leftHash);
      append("rightHash", rightHash);
      append("nullsEqual", flags(0));
      append("bindingCompatible", flags(1));
   }

   mlir::Value lowerBag(gpm::BagOp bagOp) {
      for (auto attr : bagOp.getMapping()) {
         auto def = mlir::cast<tuples::ColumnDefAttr>(attr);
         bool nullable = llvm::any_of(mlir::cast<mlir::ArrayAttr>(def.getFromExisting()), [](mlir::Attribute side) {
            auto ref = mlir::dyn_cast<tuples::ColumnRefAttr>(side);
            return !ref || isNullable(&ref.getColumn());
         });
         if (nullable) widenToNullable(&def.getColumn());
      }
      mlir::OpBuilder builder(bagOp);
      auto unionOp = builder.create<relalg::UnionOp>(bagOp.getLoc(), relalg::SetSemanticAttr::get(&getContext(), relalg::SetSemantic::all), bagOp.getLeft(), bagOp.getRight(), bagOp.getMapping());
      return unionOp.getResult();
   }
   mlir::Value lowerFilter(gpm::FilterOp filterOp) {
      mlir::OpBuilder builder(filterOp);
      auto selection = builder.create<relalg::SelectionOp>(filterOp.getLoc(), streamType(), filterOp.getRel());
      selection.getPredicate().takeBody(filterOp.getPredicate());
      return selection.getResult();
   }
   mlir::Value lowerExtend(gpm::ExtendOp extendOp) {
      mlir::OpBuilder builder(extendOp);
      auto mapOp = builder.create<relalg::MapOp>(extendOp.getLoc(), streamType(), extendOp.getRel(), builder.getArrayAttr({extendOp.getComputed()}));
      mapOp.getPredicate().takeBody(extendOp.getExpression());
      return mapOp.getResult();
   }

   void eraseDeadNamedGraphs() {
      llvm::SmallVector<mlir::Operation*> dead;
      getOperation()->walk([&](gpm::NamedGraphOp op) {
         if (op->use_empty()) dead.push_back(op);
      });
      for (auto* op : dead) op->erase();
   }
};

} // namespace

std::unique_ptr<mlir::Pass> gpm::createUnnestGraphPatternsPass() { return std::make_unique<UnnestGraphPatternsPass>(); }
