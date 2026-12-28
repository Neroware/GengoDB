#include "gengodb/compiler/Dialect/GPM/Transforms/Passes.h"

#include "gengodb/compiler/Dialect/GPM/Transforms/UnnestGraphPatterns.h"
#include "gengodb/compiler/Dialect/GPM/IR/GPMDialect.h"
#include "gengodb/compiler/Dialect/GPM/IR/GPMOps.h"
#include "gengodb/compiler/Dialect/GPM/Transforms/BindingColumnTransformer.h"
#include "gengodb/compiler/Dialect/Variant/VariantDialect.h"
#include "gengodb/compiler/Dialect/Variant/VariantOps.h"
#include "lingodb/compiler/Dialect/DB/IR/DBOps.h"
#include "lingodb/compiler/Dialect/RelAlg/IR/RelAlgOps.h"
#include "lingodb/compiler/Dialect/TupleStream/TupleStreamOps.h"

#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/SCF/IR/SCF.h"
#include "mlir/IR/BuiltinOps.h"
#include "mlir/IR/IRMapping.h"
#include "mlir/Pass/Pass.h"

#include "llvm/ADT/MapVector.h"
#include "llvm/ADT/SetVector.h"
#include "llvm/Support/Debug.h"

#include <optional>
#include <utility>

#define DEBUG_TYPE "gpm-unnest"

namespace {
using namespace gengodb::compiler::dialect;
using namespace lingodb::compiler::dialect;
using Column = const tuples::Column*;
using gpm::unnest::Variable;
using gpm::unnest::Relation;
using gpm::unnest::Schema;

template <class... Ts>
struct Overloaded : Ts... {
   using Ts::operator()...;
};

bool isNullable(Column column) {
   return mlir::isa<db::NullableType>(column->type);
}
bool isBindingPlaceholder(mlir::Type type) {
   return mlir::isa_and_nonnull<gpm::VariableBindingType>(type);
}
bool isPatternOp(mlir::Operation* op) {
   return op && (mlir::isa<gpm::GraphPatternOp>(op) || mlir::isa<gpm::BagOp, gpm::FilterOp, gpm::ExtendOp>(op));
}
// reads the solutions of a graph pattern like a relational operator, i.e. is not part of the pattern itself
bool isPatternConsumer(mlir::Operation* op) {
   return !mlir::isa<gpm::GPMDialect>(op->getDialect()) || mlir::isa<gpm::CbdOp>(op);
}
mlir::Type getBindingType(mlir::MLIRContext* ctxt, bool nullable) {
   mlir::Type variantType = variant::VariantType::get(ctxt);
   return nullable ? static_cast<mlir::Type>(db::NullableType::get(ctxt, variantType)) : variantType;
}
void resolveBinding(gpm::CreateBindingOp op) {
   op.getResult().setType(getBindingType(op.getContext(), true));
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
Relation insertJoin(mlir::OpBuilder& builder, mlir::Location loc, std::optional<Relation> left, Relation right) {
   if (!left) return right;
   auto joinOp = builder.create<relalg::InnerJoinOp>(loc, tuples::TupleStreamType::get(builder.getContext()), left->stream, right.stream);
   joinOp.initPredicate();
   Relation result{joinOp.getResult(), left->schema, left->degrees};
   result.degrees.append(right.degrees);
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
mlir::Value mergeValues(mlir::OpBuilder& builder, mlir::Location loc, mlir::Value preferred, mlir::Value other) {
   if (other.getType() != preferred.getType()) other = builder.create<db::AsNullableOp>(loc, preferred.getType(), other);
   mlir::Value isNull = builder.create<db::IsNullOp>(loc, preferred);
   auto ifOp = builder.create<mlir::scf::IfOp>(
      loc, isNull, [&](mlir::OpBuilder& thenBuilder, mlir::Location l) { thenBuilder.create<mlir::scf::YieldOp>(l, other); },
      [&](mlir::OpBuilder& elseBuilder, mlir::Location l) { elseBuilder.create<mlir::scf::YieldOp>(l, preferred); });
   return ifOp.getResult(0);
}
mlir::LogicalResult replaceRead(tuples::GetColumnOp read, mlir::Value value) {
   mlir::Type expected = read.getType();
   if (value.getType() != expected && !isBindingPlaceholder(expected)) {
      if (!mlir::isa<db::NullableType>(expected) || mlir::isa<db::NullableType>(value.getType())) {
         return read.emitOpError("cannot read a column of type ") << value.getType() << " as " << expected;
      }
      mlir::OpBuilder builder(read);
      value = builder.create<db::AsNullableOp>(read.getLoc(), expected, value);
   }
   read.getResult().replaceAllUsesWith(value);
   read.erase();
   return mlir::success();
}
mlir::LogicalResult rebindReads(mlir::Region& expression, const Schema& schema, const Schema* fallback = nullptr) {
   auto& columns = expression.getContext()->getLoadedDialect<tuples::TupleStreamDialect>()->getColumnManager();
   llvm::SmallVector<tuples::GetColumnOp> reads;
   expression.walk([&](tuples::GetColumnOp read) { reads.push_back(read); });
   for (auto read : reads) {
      Variable variable = &read.getAttr().getColumn();
      Column column = schema.lookup(variable);
      Column fallbackColumn = fallback ? fallback->lookup(variable) : nullptr;
      if (!column && !fallbackColumn) {
         return read.emitOpError("reads variable ?") << columns.getName(variable).second << ", which is not bound by the graph pattern at this point";
      }
      mlir::OpBuilder builder(read);
      auto readColumn = [&](Column c) -> mlir::Value { return builder.create<tuples::GetColumnOp>(read.getLoc(), c->type, columns.createRef(c), read.getTuple()); };
      mlir::Value value;
      if (column && fallbackColumn && isNullable(column)) {
         value = mergeValues(builder, read.getLoc(), readColumn(column), readColumn(fallbackColumn));
      } else {
         value = readColumn(column ? column : fallbackColumn);
      }
      if (mlir::failed(replaceRead(read, value))) return mlir::failure();
   }
   return mlir::success();
}
mlir::FailureOr<Relation> insertLeftJoin(mlir::OpBuilder& builder, mlir::Location loc, Relation left, Relation right, llvm::ArrayRef<gpm::FilterOp> condition) {
   auto& columns = builder.getContext()->getLoadedDialect<tuples::TupleStreamDialect>()->getColumnManager();
   auto joinOp = builder.create<relalg::OuterJoinOp>(loc, tuples::TupleStreamType::get(builder.getContext()), left.stream, right.stream, builder.getArrayAttr({}));
   joinOp.initPredicate();
   Relation result{joinOp.getResult(), left.schema, left.degrees};
   std::string padScope = columns.getUniqueScope("optional");
   llvm::SmallVector<mlir::Attribute> padding, merges;
   auto padColumn = [&](llvm::StringRef scope, llvm::StringRef name, Column rightColumn, mlir::Type type) {
      auto def = columns.createDef(scope, name, builder.getArrayAttr({columns.createRef(rightColumn)}));
      def.getColumn().type = type;
      padding.push_back(def);
      return &def.getColumn();
   };
   auto pad = [&](Variable variable, Column rightColumn) {
      return padColumn(padScope, columns.getName(variable).second, rightColumn, getBindingType(builder.getContext(), true));
   };
   for (Column degree : right.degrees) result.degrees.push_back(padColumn(
      columns.getUniqueScope("fuzzy"), "degree", degree, gpm::unnest::truth::getDegreeType(builder, true)));
   for (auto [variable, rightColumn] : right.schema) {
      Column leftColumn = left.schema.lookup(variable);
      if (!leftColumn) {
         result.schema[variable] = pad(variable, rightColumn);
         continue;
      }
      attachJoinKey(builder, loc, joinOp, leftColumn, rightColumn);
      if (isNullable(leftColumn)) result.schema[variable] = mergeColumn(builder, variable, leftColumn, pad(variable, rightColumn), merges);
   }
   for (auto filter : condition) {
      auto& body = filter.getPredicate();
      if (mlir::failed(rebindReads(body, left.schema, &right.schema))) return mlir::failure();
      joinOp.addPredicate([&](mlir::Value tuple, mlir::OpBuilder& predicateBuilder) {
         mlir::IRMapping mapping;
         mapping.map(body.getArgument(0), tuple);
         for (auto& op : body.front().without_terminator()) predicateBuilder.clone(op, mapping);
         return mapping.lookup(body.front().getTerminator()->getOperand(0));
      });
   }
   joinOp.setMappingAttr(builder.getArrayAttr(padding));
   if (!merges.empty()) joinOp->setAttr(gpm::kMergedColumnsAttr, builder.getArrayAttr(merges));
   return result;
}
Relation insertUnion(mlir::OpBuilder& builder, mlir::Location loc, Relation left, Relation right) {
   auto& columns = builder.getContext()->getLoadedDialect<tuples::TupleStreamDialect>()->getColumnManager();
   llvm::SetVector<Variable> variables;
   for (auto [variable, column] : left.schema) variables.insert(variable);
   for (auto [variable, column] : right.schema) variables.insert(variable);
   auto source = [&](Column column) -> mlir::Attribute {
      return column ? static_cast<mlir::Attribute>(columns.createRef(column)) : static_cast<mlir::Attribute>(builder.getUnitAttr());
   };
   std::string scope = columns.getUniqueScope("union");
   Schema schema;
   llvm::SmallVector<mlir::Attribute> mapping;
   for (Variable variable : variables) {
      Column leftColumn = left.schema.lookup(variable);
      Column rightColumn = right.schema.lookup(variable);
      bool nullable = !leftColumn || !rightColumn || isNullable(leftColumn) || isNullable(rightColumn);
      auto def = columns.createDef(scope, columns.getName(variable).second, builder.getArrayAttr({source(leftColumn), source(rightColumn)}));
      def.getColumn().type = getBindingType(builder.getContext(), nullable);
      mapping.push_back(def);
      schema[variable] = &def.getColumn();
   }
   assert(left.degrees.size() <= 1 && right.degrees.size() <= 1 && "truth degrees of union branches must be combined");
   llvm::SmallVector<Column> degrees;
   if (!left.degrees.empty() || !right.degrees.empty()) {
      Column leftDegree = left.degrees.empty() ? nullptr : left.degrees.front();
      Column rightDegree = right.degrees.empty() ? nullptr : right.degrees.front();
      bool nullable = !leftDegree || !rightDegree || isNullable(leftDegree) || isNullable(rightDegree);
      auto def = columns.createDef(columns.getUniqueScope("fuzzy"), "degree", builder.getArrayAttr({source(leftDegree), source(rightDegree)}));
      def.getColumn().type = gpm::unnest::truth::getDegreeType(builder, nullable);
      mapping.push_back(def);
      degrees.push_back(&def.getColumn());
   }
   auto semantic = relalg::SetSemanticAttr::get(builder.getContext(), relalg::SetSemantic::all);
   mlir::Value stream = builder.create<relalg::UnionOp>(loc, semantic, left.stream, right.stream, builder.getArrayAttr(mapping));
   return {stream, std::move(schema), std::move(degrees)};
}
mlir::FailureOr<Relation> insertSelection(mlir::OpBuilder& builder, Relation input, const gpm::unnest::Filter& filter) {
   auto selection = builder.create<relalg::SelectionOp>(filter.op.getLoc(), tuples::TupleStreamType::get(builder.getContext()), input.stream);
   selection.getPredicate().takeBody(filter.op.getPredicate());
   if (mlir::failed(rebindReads(selection.getPredicate(), input.schema))) return mlir::failure();
   return Relation{selection.getResult(), std::move(input.schema), std::move(input.degrees)};
}
mlir::FailureOr<Relation> insertMap(mlir::OpBuilder& builder, Relation input, const gpm::unnest::Extend& extend) {
   auto& columns = builder.getContext()->getLoadedDialect<tuples::TupleStreamDialect>()->getColumnManager();
   auto& expression = extend.op.getExpression();
   if (mlir::failed(rebindReads(expression, input.schema))) return mlir::failure();
   expression.walk(resolveBinding);
   mlir::Type type = expression.front().getTerminator()->getOperand(0).getType();
   if (isBindingPlaceholder(type)) return extend.op.emitOpError("expression must return a variable or the result of a gpm.create_binding");
   Column target = createColumn(columns.getUniqueScope("bind"), columns.getName(extend.target).second, type);
   auto map = builder.create<relalg::MapOp>(extend.op.getLoc(), tuples::TupleStreamType::get(builder.getContext()), input.stream, builder.getArrayAttr({columns.createDef(target)}));
   map.getPredicate().takeBody(expression);
   map->setAttr(gpm::kBindAttr, builder.getUnitAttr());
   Relation result{map.getResult(), std::move(input.schema), std::move(input.degrees)};
   result.schema[extend.target] = target;
   return result;
}
llvm::SmallVector<mlir::Value> findRoots(mlir::ModuleOp module) {
   llvm::SetVector<mlir::Value> roots;
   module->walk([&](mlir::Operation* op) {
      if (!isPatternConsumer(op) || op->getParentOfType<gpm::GraphPatternOp>()) return;
      for (mlir::Value operand : op->getOperands()) {
         if (isPatternOp(operand.getDefiningOp())) roots.insert(operand);
      }
   });
   return roots.takeVector();
}
void eraseUnusedPatternOps(mlir::ModuleOp module) {
   for (bool erased = true; erased;) {
      llvm::SmallVector<mlir::Operation*> unused;
      module->walk([&](mlir::Operation* op) {
         if (mlir::isa<gpm::GPMDialect>(op->getDialect()) && op->getNumResults() == 1 && op->use_empty() && !op->getParentOfType<gpm::GraphPatternOp>()) {
            unused.push_back(op);
         }
      });
      for (auto* op : unused) op->erase();
      erased = !unused.empty();
   }
}
mlir::LogicalResult rebindReaders(mlir::ModuleOp module, const gpm::unnest::Pattern& pattern, const Schema& schema) {
   auto& columns = module->getContext()->getLoadedDialect<tuples::TupleStreamDialect>()->getColumnManager();
   gpm::ColumnMapper finalColumns;
   for (auto [variable, column] : schema) finalColumns[variable] = column;
   gpm::BindingColumnTransformer transformer(module->getContext());
   bool failed = false;
   module->walk([&](mlir::Operation* op) {
      transformer.remapColumnsOf(op, finalColumns);
      if (auto read = mlir::dyn_cast<tuples::GetColumnOp>(op)) {
         if (read.getType() != read.getAttr().getColumn().type && isBindingPlaceholder(read.getType())) read.getResult().setType(read.getAttr().getColumn().type);
      }
      op->getAttrDictionary().walk([&](tuples::ColumnRefAttr ref) {
         if (pattern.variables.contains(&ref.getColumn()) && !finalColumns.count(&ref.getColumn())) {
            op->emitOpError("reads variable ?") << columns.getName(&ref.getColumn()).second << ", which the graph pattern does not bind";
            failed = true;
         }
      });
   });
   return mlir::failure(failed);
}
void resolveRelationalInput(mlir::ModuleOp module) {
   auto* ctxt = module->getContext();
   auto& columns = ctxt->getLoadedDialect<tuples::TupleStreamDialect>()->getColumnManager();
   module->walk([&](mlir::Operation* op) {
      if (auto binding = mlir::dyn_cast<gpm::CreateBindingOp>(op)) resolveBinding(binding);
      if (auto map = mlir::dyn_cast<relalg::MapOp>(op)) {
         auto results = map.getPredicate().front().getTerminator()->getOperands();
         for (auto [attr, result] : llvm::zip(map.getComputedCols(), results)) {
            auto& column = mlir::cast<tuples::ColumnDefAttr>(attr).getColumn();
            if (isBindingPlaceholder(column.type)) column.type = result.getType();
         }
      }
      static auto canBeUnbound = [](mlir::Operation* op, tuples::ColumnDefAttr def) -> bool {
         if (mlir::isa<gpm::GPMDialect>(op->getDialect())) return false;
         auto sources = mlir::dyn_cast_or_null<mlir::ArrayAttr>(def.getFromExisting());
         if (!sources) return false;
         if (mlir::isa<relalg::OuterJoinOp, relalg::FullOuterJoinOp, relalg::SingleJoinOp>(op)) return true;
         return llvm::any_of(sources, [](mlir::Attribute source) {
            auto ref = mlir::dyn_cast<tuples::ColumnRefAttr>(source);
            return !ref || isNullable(&ref.getColumn());
         });
      };
      op->getAttrDictionary().walk([&](tuples::ColumnDefAttr def) {
         if (isBindingPlaceholder(def.getColumn().type)) def.getColumn().type = getBindingType(ctxt, canBeUnbound(op, def));
      });
      if (auto read = mlir::dyn_cast<tuples::GetColumnOp>(op); read && isBindingPlaceholder(read.getType())) {
         read.getResult().setType(read.getAttr().getColumn().type);
      }
      if (!mlir::isa<gpm::TriplePatternOp, gpm::PathOp>(op)) return;
      for (auto name : {"s", "p", "o"}) {
         auto term = op->getAttrOfType<gpm::VariableTermAttr>(name);
         if (term && term.getProducedBinding() && term.getProducedBinding().getFromExisting()) {
            op->setAttr(name, gpm::VariableTermAttr::get(ctxt, columns.createDef(&term.getProducedBinding().getColumn())));
         }
      }
   });
}

} // namespace

namespace gengodb::compiler::dialect::gpm::unnest {

namespace {
mlir::Value createMap(mlir::OpBuilder& builder, mlir::Location loc, mlir::Value stream, llvm::ArrayRef<Column> targets, llvm::function_ref<llvm::SmallVector<mlir::Value>(mlir::OpBuilder&, mlir::Value)> fn) {
   auto& columns = builder.getContext()->getLoadedDialect<tuples::TupleStreamDialect>()->getColumnManager();
   llvm::SmallVector<mlir::Attribute> defs;
   for (Column target : targets) defs.push_back(columns.createDef(target));
   auto map = builder.create<relalg::MapOp>(loc, tuples::TupleStreamType::get(builder.getContext()), stream, builder.getArrayAttr(defs));
   auto* block = new mlir::Block;
   map.getPredicate().push_back(block);
   mlir::Value tuple = block->addArgument(tuples::TupleType::get(builder.getContext()), loc);
   mlir::OpBuilder::InsertionGuard guard(builder);
   builder.setInsertionPointToStart(block);
   builder.create<tuples::ReturnOp>(loc, fn(builder, tuple));
   return map.getResult();
}
mlir::Value filterBy(mlir::OpBuilder& builder, mlir::Location loc, mlir::Value stream, Column degree, float threshold) {
   auto& columns = builder.getContext()->getLoadedDialect<tuples::TupleStreamDialect>()->getColumnManager();
   auto selection = builder.create<relalg::SelectionOp>(loc, tuples::TupleStreamType::get(builder.getContext()), stream);
   auto* block = new mlir::Block;
   selection.getPredicate().push_back(block);
   mlir::Value tuple = block->addArgument(tuples::TupleType::get(builder.getContext()), loc);
   mlir::OpBuilder::InsertionGuard guard(builder);
   builder.setInsertionPointToStart(block);
   mlir::Value value = builder.create<tuples::GetColumnOp>(loc, degree->type, columns.createRef(degree), tuple);
   mlir::Value bound = builder.create<mlir::arith::ConstantOp>(loc, builder.getF32FloatAttr(threshold));
   mlir::Value passes = builder.create<mlir::arith::CmpFOp>(loc, mlir::arith::CmpFPredicate::OGE, value, bound);
   builder.create<tuples::ReturnOp>(loc, passes);
   return selection.getResult();
}
Column createDegreeColumn(mlir::OpBuilder& builder, llvm::StringRef name) {
   auto& columns = builder.getContext()->getLoadedDialect<tuples::TupleStreamDialect>()->getColumnManager();
   return createColumn(columns.getUniqueScope("fuzzy"), name, truth::getDegreeType(builder, false));
}
Relation combineDegrees(mlir::OpBuilder& builder, mlir::Location loc, Relation input, gpm::TNorm norm) {
   if (input.degrees.size() <= 1) return input;
   Column combined = createDegreeColumn(builder, "combined");
   input.stream = createMap(builder, loc, input.stream, {combined}, [&](mlir::OpBuilder& mapBuilder, mlir::Value tuple) {
      return llvm::SmallVector<mlir::Value>{truth::emitTruthDegree(mapBuilder, loc, tuple, input.degrees, norm)};
   });
   input.degrees = {combined};
   return input;
}
} // end anonymous namespace

namespace truth {

mlir::Value emitTNorm(mlir::OpBuilder& builder, mlir::Location loc, gpm::TNorm norm, mlir::Value left, mlir::Value right) {
   switch (norm) {
      case gpm::TNorm::product: return builder.create<mlir::arith::MulFOp>(loc, left, right);
   }
   llvm_unreachable("unknown t-norm");
}
mlir::Value emitHedge(mlir::OpBuilder& builder, mlir::Location loc, gpm::Hedge hedge, mlir::Value degree) {
   switch (hedge) {
      case gpm::Hedge::very: return builder.create<mlir::arith::MulFOp>(loc, degree, degree);
      case gpm::Hedge::extremely: return builder.create<mlir::arith::MulFOp>(loc, builder.create<mlir::arith::MulFOp>(loc, degree, degree), degree);
      case gpm::Hedge::more_or_less: {
         mlir::Value wide = builder.create<mlir::arith::ExtFOp>(loc, builder.getF64Type(), degree);
         mlir::Value root = builder.create<db::RuntimeCall>(loc, builder.getF64Type(), "Sqrt", mlir::ValueRange{wide}).getRes();
         return builder.create<mlir::arith::TruncFOp>(loc, builder.getF32Type(), root);
      }
      case gpm::Hedge::negation: {
         mlir::Value one = builder.create<mlir::arith::ConstantOp>(loc, builder.getF32FloatAttr(1.0f));
         return builder.create<mlir::arith::SubFOp>(loc, one, degree);
      }
   }
   llvm_unreachable("unknown hedge");
}
mlir::Value emitTruthDegree(mlir::OpBuilder& builder, mlir::Location loc, mlir::Value tuple, llvm::ArrayRef<Column> degrees, gpm::TNorm norm) {
   auto& columns = builder.getContext()->getLoadedDialect<tuples::TupleStreamDialect>()->getColumnManager();
   auto one = [&]() -> mlir::Value { return builder.create<mlir::arith::ConstantOp>(loc, builder.getF32FloatAttr(1.0f)); };
   mlir::Value result;
   for (Column column : degrees) {
      mlir::Value degree = builder.create<tuples::GetColumnOp>(loc, column->type, columns.createRef(column), tuple);
      if (isNullable(column)) {
         mlir::Value isNull = builder.create<db::IsNullOp>(loc, degree);
         mlir::Value value = builder.create<db::NullableGetVal>(loc, degree);
         degree = builder.create<mlir::arith::SelectOp>(loc, isNull, one(), value);
      }
      result = result ? emitTNorm(builder, loc, norm, result, degree) : degree;
   }
   return result ? result : one();
}
} // end namespace truth

Relation unnestLeaf(mlir::OpBuilder& builder, const Leaf& leaf, std::optional<gpm::TNorm> fuzzyNorm) {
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
   llvm::SmallVector<Column> degrees;
   if (mlir::isa<gpm::TriplePatternOp>(leaf.op)) {
      tuples::ColumnDefAttr degree;
      if (fuzzyNorm) {
         degrees.push_back(createDegreeColumn(builder, "degree"));
         degree = columns.createDef(degrees.back());
      }
      stream = builder.create<gpm::TriplePatternOp>(loc, tuples::TupleStreamType::get(ctxt), graph, graphRef, terms[0], terms[1], terms[2], degree);
   } else {
      auto path = mlir::cast<gpm::PathOp>(leaf.op);
      stream = builder.create<gpm::PathOp>(loc, tuples::TupleStreamType::get(ctxt), graph, graphRef, terms[0], terms[1], path.getPredicates(), path.getMinLengthAttr());
   }
   return {stream, std::move(schema), std::move(degrees)};
}
mlir::FailureOr<Relation> unnestUnion(mlir::OpBuilder& builder, const Union& unionPattern, std::optional<gpm::TNorm> fuzzyNorm) {
   std::optional<Relation> result;
   for (auto [branch, renaming] : llvm::zip(unionPattern.branches, unionPattern.renamings)) {
      auto translated = unnestGroup(builder, branch, {}, fuzzyNorm);
      if (mlir::failed(translated)) return mlir::failure();
      if (fuzzyNorm) translated = combineDegrees(builder, branch.loc, std::move(*translated), *fuzzyNorm);
      Relation renamed{translated->stream, {}, translated->degrees};
      for (auto [variable, column] : translated->schema) {
         auto it = renaming.find(variable);
         renamed.schema[it != renaming.end() ? it->second : variable] = column;
      }
      result = result ? insertUnion(builder, unionPattern.loc, std::move(*result), std::move(renamed)) : std::move(renamed);
   }
   return std::move(*result);
}
mlir::FailureOr<Relation> unnestFuzzy(mlir::OpBuilder& builder, const Fuzzy& fuzzy, std::optional<Relation> input, std::optional<gpm::TNorm> fuzzyNorm) {
   auto& columns = builder.getContext()->getLoadedDialect<tuples::TupleStreamDialect>()->getColumnManager();
   llvm::SmallVector<Column> outerDegrees;
   if (input) outerDegrees = std::exchange(input->degrees, {});
   auto result = unnestGroup(builder, fuzzy.body, std::move(input), fuzzy.norm);
   if (mlir::failed(result)) return mlir::failure();

   llvm::SmallVector<Column> targets;
   Column degree = nullptr;
   if (fuzzy.threshold || fuzzyNorm) {
      degree = createDegreeColumn(builder, "truth");
      targets.push_back(degree);
   }
   if (fuzzy.target) {
      Column truth = createColumn(columns.getUniqueScope("truth"), columns.getName(fuzzy.target).second, getBindingType(builder.getContext(), false));
      targets.push_back(truth);
      result->schema[fuzzy.target] = truth;
   }
   if (!targets.empty()) {
      result->stream = createMap(builder, fuzzy.loc, result->stream, targets, [&](mlir::OpBuilder& mapBuilder, mlir::Value tuple) {
         mlir::Value value = truth::emitTruthDegree(mapBuilder, fuzzy.loc, tuple, result->degrees, fuzzy.norm);
         if (fuzzy.hedge) value = truth::emitHedge(mapBuilder, fuzzy.loc, *fuzzy.hedge, value);
         llvm::SmallVector<mlir::Value> values;
         if (degree) values.push_back(value);
         if (fuzzy.target) values.push_back(mapBuilder.create<variant::CreateScalarOp>(fuzzy.loc, getBindingType(mapBuilder.getContext(), false), value));
         return values;
      });
   }
   if (fuzzy.threshold) result->stream = filterBy(builder, fuzzy.loc, result->stream, degree, *fuzzy.threshold);
   result->degrees = std::move(outerDegrees);
   if (fuzzyNorm) result->degrees.push_back(degree);
   return result;
}
mlir::FailureOr<Relation> unnestGroup(mlir::OpBuilder& builder, const Group& group, std::optional<Relation> input, std::optional<gpm::TNorm> fuzzyNorm) {
   std::optional<Relation> result = std::move(input);
   auto join = [&](mlir::FailureOr<Relation> right, mlir::Location loc) -> mlir::LogicalResult {
      if (mlir::failed(right)) return mlir::failure();
      result = insertJoin(builder, loc, std::move(result), std::move(*right));
      return mlir::success();
   };
   auto replace = [&](mlir::FailureOr<Relation> next) -> mlir::LogicalResult {
      if (mlir::failed(next)) return mlir::failure();
      result = std::move(*next);
      return mlir::success();
   };
   for (const auto& element : group.elements) {
      mlir::LogicalResult status = std::visit(Overloaded{
         [&](const Leaf& leaf) { return join(unnestLeaf(builder, leaf, fuzzyNorm), leaf.op->getLoc()); },
         [&](const Group& sub) { return join(unnestGroup(builder, sub, {}, fuzzyNorm), sub.loc); },
         [&](const Union& unionPattern) { return join(unnestUnion(builder, unionPattern, fuzzyNorm), unionPattern.loc); },
         [&](const Fuzzy& fuzzy) { return replace(unnestFuzzy(builder, fuzzy, std::move(result), fuzzyNorm)); },
         [&](const Optional& optional) {
            Relation left = orUnit(builder, optional.loc, std::move(result));
            auto body = unnestGroup(builder, optional.body, {}, fuzzyNorm);
            if (mlir::failed(body)) return mlir::failure();
            return replace(insertLeftJoin(builder, optional.loc, std::move(left), std::move(*body), optional.condition));
         },
         [&](const Filter& filter) { return replace(insertSelection(builder, orUnit(builder, filter.op.getLoc(), std::move(result)), filter)); },
         [&](const Extend& extend) { return replace(insertMap(builder, orUnit(builder, extend.op.getLoc(), std::move(result)), extend)); },
      },
      element.node);
      if (mlir::failed(status)) return mlir::failure();
   }
   return orUnit(builder, group.loc, std::move(result));
}

} // namespace gengodb::compiler::dialect::gpm::unnest

namespace {

mlir::LogicalResult unnest(mlir::Value root) {
   mlir::Operation* rootOp = root.getDefiningOp();
   if (llvm::any_of(root.getUsers(), [](mlir::Operation* user) { return !isPatternConsumer(user); })) {
      return rootOp->emitOpError("result is read both by graph patterns and by relational operators");
   }
   auto pattern = gengodb::compiler::dialect::gpm::unnest::readPattern(root);
   if (mlir::failed(pattern)) return mlir::failure();

   LLVM_DEBUG({
      llvm::dbgs() << "gpm-unnest-patterns: pattern tree\n";
      print(pattern->root, llvm::dbgs(), 1);
   });

   mlir::OpBuilder builder(rootOp);
   auto result = unnestGroup(builder, pattern->root);
   if (mlir::failed(result)) return mlir::failure();

   auto module = rootOp->getParentOfType<mlir::ModuleOp>();
   root.replaceAllUsesWith(result->stream);
   eraseUnusedPatternOps(module);
   return rebindReaders(module, *pattern, result->schema);
}

class UnnestGraphPatternsPass : public mlir::PassWrapper<UnnestGraphPatternsPass, mlir::OperationPass<mlir::ModuleOp>> {
   virtual llvm::StringRef getArgument() const override { return "gpm-unnest-patterns"; }

   public:
   MLIR_DEFINE_EXPLICIT_INTERNAL_INLINE_TYPE_ID(UnnestGraphPatternsPass)

   void getDependentDialects(mlir::DialectRegistry& registry) const override {
      registry.insert<mlir::arith::ArithDialect, mlir::scf::SCFDialect, variant::VariantDialect>();
   }

   void runOnOperation() override {
      for (mlir::Value root : findRoots(getOperation())) {
         if (mlir::failed(unnest(root))) return signalPassFailure();
      }
      resolveRelationalInput(getOperation());
   }
};

} // namespace

std::unique_ptr<mlir::Pass> gpm::createUnnestGraphPatternsPass() { return std::make_unique<UnnestGraphPatternsPass>(); }
