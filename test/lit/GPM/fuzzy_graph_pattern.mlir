// RUN: mlir-db-opt %s -split-input-file -verify-diagnostics | FileCheck %s

// CHECK-LABEL: func.func @nested
func.func @nested() {
    %0 = gpm.relalg.named_graph column : @graphs::@ref({type = !gpm.graph_ref<"coffee", "file://resources/ttl/coffee-fuzzy/coffee.fttl#rdf">})
    // CHECK: gpm.fuzzy_graph_pattern %{{.*}} norm : product
    %1 = gpm.fuzzy_graph_pattern %0 norm : product (%arg0: !tuples.tuplestream) {
        %2 = gpm.relalg.triple_pattern %arg0 @graphs::@ref(?{@vars::@p({type = !gpm.variable_binding})}, id{"http://example.org/type"}, id{"http://example.org/Person"})
        // CHECK: gpm.fuzzy_graph_pattern %{{.*}} norm : product
        %3 = gpm.fuzzy_graph_pattern %2 norm : product (%arg1: !tuples.tuplestream) {
            %4 = gpm.relalg.triple_pattern %arg1 @graphs::@ref(?{@vars::@p}, id{"http://example.org/drinks"}, ?{@vars::@d({type = !gpm.variable_binding})})
            tuples.return %4 : !tuples.tuplestream
        // CHECK: } {hedge = 3 : i64}
        } {hedge = 3 : i64}
        tuples.return %3 : !tuples.tuplestream
    // CHECK: } {hedge = 0 : i64, truthDegr = #tuples.columndef<@truth::@t,!gpm.variable_binding>}
    } {hedge = 0 : i64, truthDegr = #tuples.columndef<@truth::@t,!gpm.variable_binding>}
    return
}

// -----

func.func @threshold_range() {
    %0 = gpm.relalg.named_graph column : @graphs::@ref({type = !gpm.graph_ref<"coffee", "file://resources/ttl/coffee-fuzzy/coffee.fttl#rdf">})
    // expected-error @+1 {{threshold must be in [0, 1]}}
    %1 = gpm.fuzzy_graph_pattern %0 norm : product (%arg0: !tuples.tuplestream) {
        tuples.return %arg0 : !tuples.tuplestream
    } {threshold = 1.5 : f32}
    return
}

// -----

func.func @degree_type() {
    %0 = gpm.relalg.named_graph column : @graphs::@ref({type = !gpm.graph_ref<"coffee", "file://resources/ttl/coffee-fuzzy/coffee.fttl#rdf">})
    // expected-error @+1 {{truth degree column must be of type !gpm.variable_binding}}
    %1 = gpm.fuzzy_graph_pattern %0 norm : product (%arg0: !tuples.tuplestream) {
        tuples.return %arg0 : !tuples.tuplestream
    } {truthDegr = #tuples.columndef<@truth::@t,f32>}
    return
}
