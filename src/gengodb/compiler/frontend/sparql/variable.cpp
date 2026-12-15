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
    mlir::Type type = kind == VariableKind::BINDING ? mlir::Type(gpm::VariableBindingType::get(context)) : mlir::Type(variant::VariantType::get(context));
    return nullable ? mlir::Type(db::NullableType::get(context, type)) : type;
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
