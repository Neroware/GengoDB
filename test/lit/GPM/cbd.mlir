// RUN: mlir-db-opt %s -split-input-file -verify-diagnostics -mlir-print-local-scope | FileCheck %s

// constant and variable resources
module {
    func.func @main() {
        %0 = gpm.relalg.named_graph column : @graphs::@g({type = !gpm.graph_ref<"cbd", "file://resources/ttl/cbd/cbd.ttl#rdf">})
        %1 = gpm.relalg.triple_pattern %0 @graphs::@g(?{@vars::@x({type = !variant.variant})}, id{"http://example.org/knows"}, ?{@vars::@y({type = !variant.variant})})
        //CHECK: %2 = gpm.relalg.cbd %1 @graphs::@g [id{"http://example.org/alice"}, ?{@vars::@x}] -> @cbd::@subject({type = !variant.variant}), @cbd::@predicate({type = !variant.variant}), @cbd::@object({type = !variant.variant})
        %2 = gpm.relalg.cbd %1 @graphs::@g [id{"http://example.org/alice"}, ?{@vars::@x}] -> @cbd::@subject({type = !variant.variant}), @cbd::@predicate({type = !variant.variant}), @cbd::@object({type = !variant.variant})
        return
    }
}

// -----

module {
    func.func @main() {
        %0 = gpm.relalg.named_graph column : @graphs::@g({type = !gpm.graph_ref<"cbd", "file://resources/ttl/cbd/cbd.ttl#rdf">})
        // expected-error @+1 {{requires at least one resource}}
        %1 = gpm.relalg.cbd %0 @graphs::@g [] -> @cbd::@subject({type = !variant.variant}), @cbd::@predicate({type = !variant.variant}), @cbd::@object({type = !variant.variant})
        return
    }
}

// -----

module {
    func.func @main() {
        %0 = gpm.relalg.named_graph column : @graphs::@g({type = !gpm.graph_ref<"cbd", "file://resources/ttl/cbd/cbd.ttl#rdf">})
        // expected-error @+1 {{resources must be bound variable references or identifiers}}
        %1 = gpm.relalg.cbd %0 @graphs::@g [_{"b0"}] -> @cbd::@subject({type = !variant.variant}), @cbd::@predicate({type = !variant.variant}), @cbd::@object({type = !variant.variant})
        return
    }
}

// -----

module {
    func.func @main() {
        %0 = gpm.relalg.named_graph column : @graphs::@g({type = !gpm.graph_ref<"cbd", "file://resources/ttl/cbd/cbd.ttl#rdf">})
        // expected-error @+1 {{resources must be bound variable references or identifiers}}
        %1 = gpm.relalg.cbd %0 @graphs::@g [?{@vars::@x({type = !variant.variant})}] -> @cbd::@subject({type = !variant.variant}), @cbd::@predicate({type = !variant.variant}), @cbd::@object({type = !variant.variant})
        return
    }
}

// -----

module {
    func.func @main() {
        %0 = gpm.relalg.named_graph column : @graphs::@g({type = !gpm.graph_ref<"cbd", "file://resources/ttl/cbd/cbd.ttl#rdf">})
        // expected-error @+1 {{requires a graph column of type !gpm.graph_ref}}
        %1 = gpm.relalg.cbd %0 @graphs::@other [id{"http://example.org/alice"}] -> @cbd::@subject({type = !variant.variant}), @cbd::@predicate({type = !variant.variant}), @cbd::@object({type = !variant.variant})
        return
    }
}

// -----

module {
    func.func @main() {
        %0 = gpm.relalg.named_graph column : @graphs::@g({type = !gpm.graph_ref<"cbd", "file://resources/ttl/cbd/cbd.ttl#rdf">})
        // expected-error @+1 {{subject, predicate and object must be of type !variant.variant}}
        %1 = gpm.relalg.cbd %0 @graphs::@g [id{"http://example.org/alice"}] -> @cbd::@subject({type = i32}), @cbd::@predicate({type = !variant.variant}), @cbd::@object({type = !variant.variant})
        return
    }
}
