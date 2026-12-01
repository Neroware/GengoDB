module {
  func.func @main() {
    %0 = relalg.query (){
      %1 = gpm.relalg.named_graph column : @graphs::@coffee({type = !gpm.graph_ref<"coffee", "file://resources/ttl/coffee/coffee.ttl#rdf">})
      %2 = gpm.basic_graph_pattern %1 (%arg0: !tuples.tuplestream){
        %10 = gpm.relalg.triple_pattern %arg0 @graphs::@coffee(id{"http://example.org/bob"}, id{"http://example.org/drinks"}, ?{@bgp::@drink({type = !gpm.variable_binding})})
        tuples.return %10 : !tuples.tuplestream
      }
      %3 = gpm.relalg.named_graph column : @graphs_u_1::@coffee({type = !gpm.graph_ref<"coffee", "file://resources/ttl/coffee/coffee.ttl#rdf">})
      %4 = gpm.basic_graph_pattern %3 (%arg0: !tuples.tuplestream){
        %10 = gpm.relalg.triple_pattern %arg0 @graphs_u_1::@coffee(?{@bgp_u_1::@drink({type = !gpm.variable_binding})}, id{"http://example.org/temp"}, ?{@bgp_u_1::@t({type = !gpm.variable_binding})})
        tuples.return %10 : !tuples.tuplestream
      }
      %5 = gpm.relalg.named_graph column : @graphs_u_2::@coffee({type = !gpm.graph_ref<"coffee", "file://resources/ttl/coffee/coffee.ttl#rdf">})
      %6 = gpm.basic_graph_pattern %5 (%arg0: !tuples.tuplestream){
        %10 = gpm.relalg.triple_pattern %arg0 @graphs_u_2::@coffee(?{@bgp_u_2::@drink({type = !gpm.variable_binding})}, id{"http://example.org/strong"}, ?{@bgp_u_2::@s({type = !gpm.variable_binding})})
        tuples.return %10 : !tuples.tuplestream
      }
      %7 = gpm.left_join %4, %6  mapping: {@lj::@drink({type = !gpm.variable_binding})=[@bgp_u_1::@drink,@bgp_u_2::@drink]} 
      %8 = gpm.left_join %2, %7  mapping: {@lj_u_1::@drink({type = !gpm.variable_binding})=[@bgp::@drink,@lj::@drink]} 
      %9 = relalg.materialize %8 [@lj_u_1::@drink,@bgp_u_1::@t,@bgp_u_2::@s] => ["drink", "t", "s"] : !subop.local_table<[col1$0 : !db.string, col2$0 : !db.string, col3$0 : !db.string], ["drink", "t", "s"]>
      relalg.query_return %9 : !subop.local_table<[col1$0 : !db.string, col2$0 : !db.string, col3$0 : !db.string], ["drink", "t", "s"]>
    } -> !subop.local_table<[col1$0 : !db.string, col2$0 : !db.string, col3$0 : !db.string], ["drink", "t", "s"]>
    subop.set_result 0 %0 : !subop.local_table<[col1$0 : !db.string, col2$0 : !db.string, col3$0 : !db.string], ["drink", "t", "s"]>
    return
  }
}
