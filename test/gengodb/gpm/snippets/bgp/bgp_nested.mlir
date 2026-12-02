module {
  func.func @main() {
    %0 = relalg.query (){
      %1 = gpm.relalg.named_graph column : @graphs::@coffee({type = !gpm.graph_ref<"coffee", "file://resources/ttl/coffee/coffee.ttl#rdf">})
      %2 = gpm.basic_graph_pattern %1 (%arg0: !tuples.tuplestream){
        %10 = gpm.relalg.triple_pattern %arg0 @graphs::@coffee(id{"http://example.org/bob"}, id{"http://example.org/eats"}, ?{@bgp::@what({type = !gpm.variable_binding})})
        tuples.return %10 : !tuples.tuplestream
      }
      %3 = gpm.relalg.named_graph column : @graphs_u_1::@coffee({type = !gpm.graph_ref<"coffee", "file://resources/ttl/coffee/coffee.ttl#rdf">})
      %4 = gpm.basic_graph_pattern %3 (%arg0: !tuples.tuplestream){
        %10 = gpm.relalg.triple_pattern %arg0 @graphs_u_1::@coffee(id{"http://example.org/bob"}, id{"http://example.org/drinks"}, ?{@bgp_u_1::@drink({type = !gpm.variable_binding})})
        tuples.return %10 : !tuples.tuplestream
      }
      %5 = gpm.join %2, %4  mapping: {}
      %6 = gpm.relalg.named_graph column : @graphs_u_2::@coffee({type = !gpm.graph_ref<"coffee", "file://resources/ttl/coffee/coffee.ttl#rdf">})
      %7 = gpm.basic_graph_pattern %6 (%arg0: !tuples.tuplestream){
        %10 = gpm.relalg.triple_pattern %arg0 @graphs_u_2::@coffee(?{@bgp_u_2::@drink({type = !gpm.variable_binding})}, id{"http://example.org/temp"}, ?{@bgp_u_2::@temp({type = !gpm.variable_binding})})
        tuples.return %10 : !tuples.tuplestream
      }
      %8 = gpm.join %5, %7  mapping: {@join::@drink({type = !gpm.variable_binding})=[@bgp_u_1::@drink,@bgp_u_2::@drink]}
      %9 = relalg.materialize %8 [@bgp::@what,@join::@drink,@bgp_u_2::@temp] => ["what", "drink", "temp"] : !subop.local_table<[col1$0 : !db.string, col2$0 : !db.string, col3$0 : !db.string], ["what", "drink", "temp"]>
      relalg.query_return %9 : !subop.local_table<[col1$0 : !db.string, col2$0 : !db.string, col3$0 : !db.string], ["what", "drink", "temp"]>
    } -> !subop.local_table<[col1$0 : !db.string, col2$0 : !db.string, col3$0 : !db.string], ["what", "drink", "temp"]>
    subop.set_result 0 %0 : !subop.local_table<[col1$0 : !db.string, col2$0 : !db.string, col3$0 : !db.string], ["what", "drink", "temp"]>
    return
  }
}
