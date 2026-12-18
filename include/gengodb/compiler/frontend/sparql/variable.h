#ifndef GENGODB_COMPILER_FRONTEND_SPARQL_VARIABLE_SEMANTIC_H
#define GENGODB_COMPILER_FRONTEND_SPARQL_VARIABLE_SEMANTIC_H

#include "lingodb/compiler/Dialect/TupleStream/ColumnManager.h"
#include "lingodb/compiler/Dialect/TupleStream/TupleStreamOpsAttributes.h"

#include "mlir/IR/Builders.h"

#include <cstdint>
#include <string>

namespace gengodb::sparql {
class VariableReference;
using VariableMapping = std::map<std::string, std::shared_ptr<VariableReference>>;

enum class VariableKind : uint8_t {
    BINDING,                        // SPARQL variable or term which may be unbound (!gpm.variable_binding)
    VALUE,                          // result of a relational operator (!variant.variant)
    NULLABLE_VALUE,                 // like VALUE, but may be null (!db.nullable<!variant.variant>)
};

class VariableReference {
    public:
    VariableReference(std::string scope, std::string name, VariableKind kind)
        : scope(std::move(scope)), name(std::move(name)), kind(kind) {}

    std::string scope;
    std::string name;
    VariableKind kind;

    mlir::Type getType(mlir::MLIRContext* context) const;
    lingodb::compiler::dialect::tuples::ColumnDefAttr createDef(mlir::OpBuilder& builder, lingodb::compiler::dialect::tuples::ColumnManager& columnManager) const;
    lingodb::compiler::dialect::tuples::ColumnDefAttr createDef(mlir::OpBuilder& builder, lingodb::compiler::dialect::tuples::ColumnManager& columnManager, mlir::Attribute fromExisting) const;
    lingodb::compiler::dialect::tuples::ColumnRefAttr createRef(mlir::OpBuilder& builder, lingodb::compiler::dialect::tuples::ColumnManager& columnManager) const;
};

} // namespace gengodb::sparql::ast

#endif // GENGODB_COMPILER_FRONTEND_SPARQL_VARIABLE_SEMANTIC_H
