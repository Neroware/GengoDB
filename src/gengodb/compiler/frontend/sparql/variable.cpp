#include "gengodb/compiler/frontend/sparql/variable.h"

#include "gengodb/compiler/Dialect/GPM/IR/GPMOps.h"
#include "gengodb/compiler/Dialect/Variant/VariantOps.h"
#include "lingodb/compiler/Dialect/DB/IR/DBOps.h"

namespace gengodb::sparql {
namespace db = lingodb::compiler::dialect::db;
namespace tuples = lingodb::compiler::dialect::tuples;
namespace gpm = gengodb::compiler::dialect::gpm;
namespace variant = gengodb::compiler::dialect::variant;

mlir::Type VariableReference::getType(mlir::MLIRContext* context) const {
    switch (kind) {
        case VariableKind::BINDING: return gpm::VariableBindingType::get(context);
        case VariableKind::VALUE: return variant::VariantType::get(context);
        case VariableKind::NULLABLE_VALUE: return db::NullableType::get(context, variant::VariantType::get(context));
    }
    llvm_unreachable("invalid VariableKind");
}

tuples::ColumnDefAttr VariableReference::createDef(mlir::OpBuilder& builder, tuples::ColumnManager& columnManager) const {
    return createDef(builder, columnManager, mlir::Attribute());
}

tuples::ColumnDefAttr VariableReference::createDef(mlir::OpBuilder& builder, tuples::ColumnManager& columnManager, mlir::Attribute fromExisting) const {
    auto def = columnManager.createDef(scope, name, fromExisting);
    def.getColumn().type = getType(builder.getContext());
    return def;
}

tuples::ColumnRefAttr VariableReference::createRef(mlir::OpBuilder& builder, tuples::ColumnManager& columnManager) const {
    auto ref = columnManager.createRef(scope, name);
    ref.getColumn().type = getType(builder.getContext());
    return ref;
}

} // namespace gengodb::sparql::ast
