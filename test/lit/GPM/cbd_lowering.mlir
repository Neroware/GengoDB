// RUN: mlir-db-opt %s --gpm-unnest-patterns --to-graph-subop | FileCheck %s

// The description reads the solutions of a graph pattern directly and gets its graph only from the column reference.
//CHECK-LABEL: func.func @describe
//CHECK-NOT: gpm.
//CHECK: gsubop.get_external_graph
// constant resource
//CHECK: gsubop.create_identifier{name = "cbd", id = "http://example.org/alice"}
//CHECK: gsubop.identifier_valid
// variable resource
//CHECK: subop.materialize {{.*}}@vars{{.*}}::@x
//CHECK: variant.resolve_node
// closure over the blank nodes
//CHECK: subop.loop
//CHECK: @edges{{.*}}::@outgoing
//CHECK: gsubop.scan_edge_set
//CHECK: db.runtime_call "RdfNodeType"
//CHECK: subop.loop_continue
// triples of all visited nodes
//CHECK: gsubop.scan_edge_set
//CHECK: variant.create_node_ref
//CHECK: variant.create_node_ref
//CHECK: variant.create_node_ref
//CHECK: relalg.materialize
module {
    func.func @describe() {
        %res = relalg.query (){
            %0 = gpm.relalg.named_graph column : @graphs::@g({type = !gpm.graph_ref<"cbd", "file://resources/ttl/cbd/cbd.ttl#rdf">})
            %1 = gpm.basic_graph_pattern %0 (%arg0: !tuples.tuplestream) {
                %4 = gpm.relalg.triple_pattern %arg0 @graphs::@g(?{@vars::@x({type = !gpm.variable_binding})}, id{"http://example.org/knows"}, ?{@vars::@y({type = !gpm.variable_binding})})
                tuples.return %4 : !tuples.tuplestream
            }
            %2 = gpm.relalg.cbd %1 @graphs::@g [id{"http://example.org/alice"}, ?{@vars::@x}] -> @cbd::@subject({type = !variant.variant}), @cbd::@predicate({type = !variant.variant}), @cbd::@object({type = !variant.variant})
            %3 = relalg.materialize %2 [@cbd::@subject, @cbd::@predicate, @cbd::@object] => ["subject", "predicate", "object"] : !subop.local_table<[s$0 : !db.string, p$0 : !db.string, o$0 : !db.string], ["subject", "predicate", "object"]>
            relalg.query_return %3 : !subop.local_table<[s$0 : !db.string, p$0 : !db.string, o$0 : !db.string], ["subject", "predicate", "object"]>
        } -> !subop.local_table<[s$0 : !db.string, p$0 : !db.string, o$0 : !db.string], ["subject", "predicate", "object"]>
        subop.set_result 0 %res : !subop.local_table<[s$0 : !db.string, p$0 : !db.string, o$0 : !db.string], ["subject", "predicate", "object"]>
        return
    }
}
