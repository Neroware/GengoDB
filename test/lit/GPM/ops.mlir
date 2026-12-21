// RUN: mlir-db-opt -allow-unregistered-dialect %s -split-input-file -mlir-print-debuginfo -mlir-print-local-scope  | FileCheck %s
module {
    func.func @main() {
        //CHECK: %0 = gpm.relalg.named_graph column : @graphs::@ref({type = !gpm.graph_ref<"coffee", "file://resources/ttl/coffee/coffee.ttl#rdf">})
        %0 = gpm.relalg.named_graph column : @graphs::@ref({type = !gpm.graph_ref<"coffee", "file://resources/ttl/coffee/coffee.ttl#rdf">})
        //CHECK: %1 = gpm.basic_graph_pattern %0 (%arg0: !tuples.tuplestream){
        %1 = gpm.basic_graph_pattern %0 (%arg0 : !tuples.tuplestream){
            //CHECK: %2 = gpm.relalg.triple_pattern %arg0 @graphs::@ref(id{"http://example.org/bob"}, ?{@vars::@what({type = !gpm.variable_binding})}, id{"http://example.org/coffee"})
            %2 = gpm.relalg.triple_pattern %arg0 @graphs::@ref(id{"http://example.org/bob"}, ?{@vars::@what({type = !gpm.variable_binding})}, id{"http://example.org/coffee"})
            //CHECK: %3 = gpm.filter %2 (%arg1: !tuples.tuple){
            %3 = gpm.filter %2 (%arg1: !tuples.tuple) {
                //CHECK: %5 = db.constant(1 : i64) : i1
                %4 = db.constant ( 1 ) : i1
                //CHECK: tuples.return %5 : i1
                tuples.return %4 : i1
            }
            //CHECK: %{{.*}} = gpm.extend %3 computes : @bind::@copy({type = !gpm.variable_binding}) (%arg1: !tuples.tuple){
            %5 = gpm.extend %3 computes : @bind::@copy({type = !gpm.variable_binding}) (%arg1: !tuples.tuple) {
                //CHECK: %[[READ:.*]] = tuples.getcol %arg1 @vars::@what : !gpm.variable_binding
                %6 = tuples.getcol %arg1 @vars::@what : !gpm.variable_binding
                //CHECK: %[[VALUE:.*]] = gpm.get_binding %[[READ]] -> !variant.variant
                %7 = gpm.get_binding %6 -> !variant.variant
                //CHECK: %[[BINDING:.*]] = gpm.create_binding %[[VALUE]] -> !gpm.variable_binding
                %8 = gpm.create_binding %7 -> !gpm.variable_binding
                //CHECK: tuples.return %[[BINDING]] : !gpm.variable_binding
                tuples.return %8 : !gpm.variable_binding
            }
            tuples.return %5 : !tuples.tuplestream
        }
        return
    }
}
