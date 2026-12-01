module {
  func.func @main() {
    %0 = relalg.query (){
      %1 = gpm.relalg.named_graph column : @graphs::@coffee({type = !gpm.graph_ref<"coffee", "file://resources/ttl/coffee/coffee.ttl#rdf">})
      %2 = gpm.basic_graph_pattern %1 (%arg0: !tuples.tuplestream){
        %7 = gpm.relalg.triple_pattern %arg0 @graphs::@coffee(id{"http://example.org/bob"}, id{"http://example.org/eats"}, ?{@bgp::@what({type = !gpm.variable_binding})})
        tuples.return %7 : !tuples.tuplestream
      }
      %3 = gpm.relalg.named_graph column : @graphs_u_1::@coffee({type = !gpm.graph_ref<"coffee", "file://resources/ttl/coffee/coffee.ttl#rdf">})
      %4 = gpm.basic_graph_pattern %3 (%arg0: !tuples.tuplestream){
        %7 = gpm.relalg.triple_pattern %arg0 @graphs_u_1::@coffee(id{"http://example.org/bob"}, id{"http://example.org/drinks"}, ?{@bgp_u_1::@what({type = !gpm.variable_binding})})
        tuples.return %7 : !tuples.tuplestream
      }
      %5 = gpm.join %2, %4  mapping: {@join::@what({type = !gpm.variable_binding})=[@bgp::@what,@bgp_u_1::@what]}
      %6 = relalg.materialize %5 [@join::@what] => ["what"] : !subop.local_table<[col1$0 : !db.string], ["what"]>
      relalg.query_return %6 : !subop.local_table<[col1$0 : !db.string], ["what"]>
    } -> !subop.local_table<[col1$0 : !db.string], ["what"]>
    subop.set_result 0 %0 : !subop.local_table<[col1$0 : !db.string], ["what"]>
    return
  }
}
