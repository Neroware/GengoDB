#include "gengodb/compiler/Dialect/GPM/Transforms/PatternTree.h"

#include "gengodb/compiler/Dialect/GPM/IR/GPMDialect.h"
#include "gengodb/compiler/Dialect/GPM/IR/GPMOpsAttributes.h"
#include "lingodb/compiler/Dialect/TupleStream/TupleStreamDialect.h"

#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/StringMap.h"

#include <utility>

namespace gengodb::compiler::dialect::gpm::unnest {
namespace {
using namespace lingodb::compiler::dialect;
bool isPatternOp(mlir::Operation* op) {
    return op && mlir::isa<gpm::GPMDialect>(op->getDialect()) && !mlir::isa<gpm::NamedGraphOp>(op) && op->getNumResults() == 1 &&
        mlir::isa<tuples::TupleStreamType>(op->getResult(0).getType());
}
bool isSeed(mlir::Value value) {
    return !isPatternOp(value.getDefiningOp());
}

class PatternReader {
    public:
    explicit PatternReader(mlir::MLIRContext* context)
        : columns(context->getLoadedDialect<tuples::TupleStreamDialect>()->getColumnManager()) {}

    mlir::FailureOr<Pattern> readRoot(mlir::Value root) {
        mlir::Value start = root;
        while (!isSeed(start)) {
            start = inputOf(start.getDefiningOp());
            if (!start) return mlir::failure();
        }
        if (!start.getDefiningOp<gpm::NamedGraphOp>()) {
            return mlir::emitError(root.getLoc(), "graph pattern must start at a gpm.relalg.named_graph");
        }
        Pattern pattern{Group{root.getLoc(), {}}, {}};
        if (mlir::failed(readTail(root, start, pattern.root))) 
            return mlir::failure();
        pattern.variables = std::move(variables);
        return pattern;
    }

    private:
    mlir::Value inputOf(mlir::Operation* op) {
        if (auto bag = mlir::dyn_cast<gpm::BagOp>(op)) 
            return branchStart(bag);
        return op->getOperand(0);
    }
    mlir::Value branchStart(gpm::BagOp bag) {
        llvm::DenseSet<mlir::Value> leftChain;
        for (mlir::Value value = bag.getLeft(); value; value = inputOf(value.getDefiningOp())) {
            leftChain.insert(value);
            if (isSeed(value)) break;
        }
        for (mlir::Value value = bag.getRight(); value; value = inputOf(value.getDefiningOp())) {
            if (leftChain.contains(value)) return value;
            if (isSeed(value)) break;
        }
        bag.emitOpError("union branches do not start at the same stream");
        return {};
    }
    mlir::LogicalResult readTail(mlir::Value tail, mlir::Value start, Group& group) {
        llvm::SmallVector<mlir::Operation*> chain;
        for (mlir::Value value = tail; value != start;) {
            if (isSeed(value)) {
                if (auto* op = value.getDefiningOp()) 
                    return op->emitOpError("is not supported inside a graph pattern");
                return mlir::emitError(value.getLoc(), "graph pattern reads a stream from outside of its group");
            }
            chain.push_back(value.getDefiningOp());
            value = inputOf(chain.back());
            if (!value) return mlir::failure();
        }
        for (mlir::Operation* op : llvm::reverse(chain)) {
            if (mlir::failed(readElement(op, group))) return mlir::failure();
        }
        return mlir::success();
    }
    mlir::FailureOr<Group> readRegion(mlir::Region& region, mlir::Location loc) {
        auto& block = region.front();
        auto* terminator = block.getTerminator();
        if (terminator->getNumOperands() != 1) return terminator->emitOpError("must return exactly one stream");
        auto enclosingBlankNodes = std::exchange(blankNodes, {});
        Group group{loc, {}};
        auto result = readTail(terminator->getOperand(0), block.getArgument(0), group);
        blankNodes = std::move(enclosingBlankNodes);
        if (mlir::failed(result)) return mlir::failure();
        return group;
    }
    mlir::LogicalResult readElement(mlir::Operation* op, Group& group) {
        if (mlir::isa<gpm::PathOp>(op) && fuzzyDepth > 0) return op->emitOpError("is not supported inside a fuzzy graph pattern");
        if (mlir::isa<gpm::TriplePatternOp, gpm::PathOp>(op)) {
            group.elements.push_back({readLeaf(op)});
            return mlir::success();
        }
        if (auto basic = mlir::dyn_cast<gpm::BasicGraphPatternOp>(op)) {
            auto sub = readRegion(basic.getPattern(), basic.getLoc());
            if (mlir::failed(sub)) return mlir::failure();
            group.elements.push_back({std::move(*sub)});
            return mlir::success();
        }
        if (auto optional = mlir::dyn_cast<gpm::OptionalGraphPatternOp>(op)) {
            auto body = readRegion(optional.getPattern(), optional.getLoc());
            if (mlir::failed(body)) return mlir::failure();
            group.elements.push_back({readOptional(std::move(*body), optional.getLoc())});
            return mlir::success();
        }
        if (auto bag = mlir::dyn_cast<gpm::BagOp>(op)) {
            auto unionPattern = readUnion(bag);
            if (mlir::failed(unionPattern)) return mlir::failure();
            group.elements.push_back({std::move(*unionPattern)});
            return mlir::success();
        }
        if (auto filter = mlir::dyn_cast<gpm::FilterOp>(op)) {
            group.elements.push_back({Filter{filter}});
            return mlir::success();
        }
        if (auto extend = mlir::dyn_cast<gpm::ExtendOp>(op)) {
            Variable target = &extend.getComputed().getColumn();
            variables.insert(target);
            group.elements.push_back({Extend{extend, target}});
            return mlir::success();
        }
        if (auto fuzzy = mlir::dyn_cast<gpm::FuzzyGraphPatternOp>(op)) {
            fuzzyDepth++;
            auto body = readRegion(fuzzy.getPattern(), fuzzy.getLoc());
            fuzzyDepth--;
            if (mlir::failed(body)) return mlir::failure();
            Fuzzy result{fuzzy.getLoc(), std::move(*body), fuzzy.getNorm(), fuzzy.getHedge(), {}, nullptr};
            if (auto threshold = fuzzy.getThreshold()) result.threshold = threshold->convertToFloat();
            if (auto target = fuzzy.getTruthDegrAttr()) {
                result.target = &target.getColumn();
                variables.insert(result.target);
            }
            group.elements.push_back({std::move(result)});
            return mlir::success();
        }
        return op->emitOpError("is not supported by gpm-unnest-patterns");
    }
    Leaf readLeaf(mlir::Operation* op) {
        llvm::SmallVector<mlir::Attribute, 3> terms;
        if (auto triple = mlir::dyn_cast<gpm::TriplePatternOp>(op)) {
            terms = {triple.getS(), triple.getP(), triple.getO()};
        } else {
            auto path = mlir::cast<gpm::PathOp>(op);
            terms = {path.getS(), path.getO()};
        }
        Leaf leaf{op, {}};
        for (mlir::Attribute term : terms) leaf.slots.push_back(readSlot(term));
        return leaf;
    }
    Slot readSlot(mlir::Attribute term) {
        if (auto variable = mlir::dyn_cast<gpm::VariableTermAttr>(term)) {
            Variable column = variable.hasBinding() ? &variable.getBindingReference().getColumn() : &variable.getProducedBinding().getColumn();
            variables.insert(column);
            return {column, {}};
        }
        if (auto blankNode = mlir::dyn_cast<gpm::BNodeTermAttr>(term)) {
            auto label = blankNode.getLocalId().getValue();
            Variable& column = blankNodes[label];
            if (!column) column = &columns.createDef(columns.getUniqueScope("bnode"), label).getColumn();
            return {column, {}};
        }
        return {nullptr, term};
    }
    static Optional readOptional(Group body, mlir::Location loc) {
        Optional optional{loc, std::move(body), {}};
        auto& elements = optional.body.elements;
        while (!elements.empty() && std::holds_alternative<Filter>(elements.back().node)) {
            optional.condition.insert(optional.condition.begin(), std::get<Filter>(elements.back().node).op);
            elements.pop_back();
        }
        return optional;
    }
    mlir::FailureOr<Union> readUnion(gpm::BagOp bag) {
        mlir::Value start = branchStart(bag);
        if (!start) return mlir::failure();
        Union result{bag.getLoc(), {}, {}};
        std::pair<size_t, size_t> sides[2];
        mlir::Value branches[2] = {bag.getLeft(), bag.getRight()};
        for (size_t side = 0; side < 2; side++) {
            Group branch{bag.getLoc(), {}};
            if (mlir::failed(readTail(branches[side], start, branch))) return mlir::failure();
            size_t begin = result.branches.size();
            appendBranch(result, std::move(branch));
            sides[side] = {begin, result.branches.size()};
        }
        for (auto attr : bag.getMapping()) {
            auto merged = mlir::cast<tuples::ColumnDefAttr>(attr);
            variables.insert(&merged.getColumn());
            auto sources = mlir::cast<mlir::ArrayAttr>(merged.getFromExisting());
            for (size_t side = 0; side < 2; side++) {
                auto source = mlir::dyn_cast<tuples::ColumnRefAttr>(sources[side]);
                if (!source) continue;
                for (size_t i = sides[side].first; i < sides[side].second; i++) {
                rename(result.renamings[i], &source.getColumn(), &merged.getColumn());
                }
            }
        }
        return result;
    }
    static void appendBranch(Union& result, Group branch) {
        if (branch.elements.size() == 1 && std::holds_alternative<Union>(branch.elements.front().node)) {
            auto& nested = std::get<Union>(branch.elements.front().node);
            for (auto& nestedBranch : nested.branches) result.branches.push_back(std::move(nestedBranch));
            for (auto& renaming : nested.renamings) result.renamings.push_back(std::move(renaming));
            return;
        }
        result.branches.push_back(std::move(branch));
        result.renamings.emplace_back();
    }
    static void rename(VariableRenaming& renaming, Variable from, Variable to) {
        bool renamed = false;
        for (auto& [original, current] : renaming) {
            if (current == from) {
                current = to;
                renamed = true;
            }
        }
        if (!renamed) renaming[from] = to;
    }

    private:
    tuples::ColumnManager& columns;
    llvm::DenseSet<Variable> variables;
    llvm::StringMap<Variable> blankNodes;
    unsigned fuzzyDepth = 0;
};

class Printer {
    public:
    Printer(llvm::raw_ostream& os, mlir::MLIRContext* context)
        : os(os), columns(context->getLoadedDialect<tuples::TupleStreamDialect>()->getColumnManager()) {}

    void print(const Group& group, unsigned indent) {
        line(indent) << "group\n";
        for (const auto& element : group.elements) print(element, indent + 1);
    }

    private:
    void print(const Element& element, unsigned indent) {
        std::visit([&](const auto& node) { print(node, indent); }, element.node);
    }
    void print(const Leaf& leaf, unsigned indent) {
        line(indent) << (mlir::isa<gpm::PathOp>(leaf.op) ? "path" : "triple") << " (";
        llvm::interleaveComma(leaf.slots, os, [&](const Slot& slot) {
            if (slot.variable) {
                os << variable(slot.variable);
            } else {
                os << slot.constant;
            }
        });
        os << ")\n";
    }
    void print(const Filter&, unsigned indent) { line(indent) << "filter\n"; }
    void print(const Extend& extend, unsigned indent) { line(indent) << "bind " << variable(extend.target) << "\n"; }
    void print(const Optional& optional, unsigned indent) {
        line(indent) << "optional (" << optional.condition.size() << " condition filters)\n";
        print(optional.body, indent + 1);
    }
    void print(const Union& unionPattern, unsigned indent) {
        line(indent) << "union\n";
        for (auto [branch, renaming] : llvm::zip(unionPattern.branches, unionPattern.renamings)) {
            auto& out = line(indent + 1) << "branch";
            for (auto [from, to] : renaming) out << " " << variable(from) << "->" << variable(to);
            out << "\n";
            print(branch, indent + 2);
        }
    }
    void print(const Fuzzy& fuzzy, unsigned indent) {
        line(indent) << "fuzzy norm=" << gpm::stringifyTNorm(fuzzy.norm);
        if (fuzzy.hedge) os << " hedge=" << gpm::stringifyHedge(*fuzzy.hedge);
        if (fuzzy.threshold) os << " threshold=" << *fuzzy.threshold;
        if (fuzzy.target) os << " target=" << variable(fuzzy.target);
        os << "\n";
        print(fuzzy.body, indent + 1);
    }
    llvm::raw_ostream& line(unsigned indent) { return os.indent(2 * indent); }
    std::string variable(Variable column) {
        auto [scope, name] = columns.getName(column);
        return "?" + scope + "::" + name;
    }

    llvm::raw_ostream& os;
    tuples::ColumnManager& columns;
};

} // namespace

mlir::FailureOr<Pattern> readPattern(mlir::Value root) {
   return PatternReader(root.getContext()).readRoot(root);
}

void print(const Group& group, llvm::raw_ostream& os, unsigned indent) {
   Printer(os, group.loc.getContext()).print(group, indent);
}

} // namespace gengodb::compiler::dialect::gpm::unnest
