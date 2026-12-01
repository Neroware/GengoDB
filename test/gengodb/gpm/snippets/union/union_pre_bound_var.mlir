module {
  func.func @main() {
    %0 = relalg.query (){
      %1 = gpm.relalg.named_graph column : @graphs::@coffee({type = !gpm.graph_ref<"coffee", "file://resources/ttl/coffee/coffee.ttl#rdf">})
      %2 = gpm.basic_graph_pattern %1 (%arg0: !tuples.tuplestream){
        %10 = gpm.relalg.triple_pattern %arg0 @graphs::@coffee(?{@bgp::@who({type = !gpm.variable_binding})}, id{"http://example.org/eats"}, id{"http://example.org/sushi"})
        tuples.return %10 : !tuples.tuplestream
      }
      %3 = gpm.relalg.named_graph column : @graphs_u_1::@coffee({type = !gpm.graph_ref<"coffee", "file://resources/ttl/coffee/coffee.ttl#rdf">})
      %4 = gpm.basic_graph_pattern %3 (%arg0: !tuples.tuplestream){
        %10 = gpm.relalg.triple_pattern %arg0 @graphs_u_1::@coffee(?{@bgp_u_1::@who({type = !gpm.variable_binding})}, id{"http://example.org/drinks"}, ?{@bgp_u_1::@what({type = !gpm.variable_binding})})
        tuples.return %10 : !tuples.tuplestream
      }
      %5 = gpm.relalg.named_graph column : @graphs_u_2::@coffee({type = !gpm.graph_ref<"coffee", "file://resources/ttl/coffee/coffee.ttl#rdf">})
      %6 = gpm.basic_graph_pattern %5 (%arg0: !tuples.tuplestream){
        %10 = gpm.relalg.triple_pattern %arg0 @graphs_u_2::@coffee(?{@bgp_u_2::@who({type = !gpm.variable_binding})}, id{"http://example.org/age"}, ?{@bgp_u_2::@what({type = !gpm.variable_binding})})
        tuples.return %10 : !tuples.tuplestream
      }
      %7 = gpm.bag %4, %6  mapping: {@union::@who({type = !gpm.variable_binding})=[@bgp_u_1::@who,@bgp_u_2::@who], @union::@what({type = !gpm.variable_binding})=[@bgp_u_1::@what,@bgp_u_2::@what]}
      %8 = gpm.join %2, %7  mapping: {@join::@who({type = !gpm.variable_binding})=[@bgp::@who,@union::@who]}
      %9 = relalg.materialize %8 [@join::@who,@union::@what] => ["who", "what"] : !subop.local_table<[col1$0 : !db.string, col2$0 : !db.string], ["who", "what"]>
      relalg.query_return %9 : !subop.local_table<[col1$0 : !db.string, col2$0 : !db.string], ["who", "what"]>
    } -> !subop.local_table<[col1$0 : !db.string, col2$0 : !db.string], ["who", "what"]>
    subop.set_result 0 %0 : !subop.local_table<[col1$0 : !db.string, col2$0 : !db.string], ["who", "what"]>
    return
  }
}
