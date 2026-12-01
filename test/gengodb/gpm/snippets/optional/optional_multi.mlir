module {
  func.func @main() {
    %0 = relalg.query (){
      %1 = gpm.relalg.named_graph column : @graphs::@coffee({type = !gpm.graph_ref<"coffee", "file://resources/ttl/coffee/coffee.ttl#rdf">})
      %2 = gpm.basic_graph_pattern %1 (%arg0: !tuples.tuplestream){
        %7 = gpm.relalg.triple_pattern %arg0 @graphs::@coffee(?{@bgp::@who({type = !gpm.variable_binding})}, id{"http://example.org/eats"}, ?{@bgp::@what({type = !gpm.variable_binding})})
        tuples.return %7 : !tuples.tuplestream
      }
      %3 = gpm.relalg.named_graph column : @graphs_u_1::@coffee({type = !gpm.graph_ref<"coffee", "file://resources/ttl/coffee/coffee.ttl#rdf">})
      %4 = gpm.basic_graph_pattern %3 (%arg0: !tuples.tuplestream){
        %7 = gpm.relalg.triple_pattern %arg0 @graphs_u_1::@coffee(?{@bgp_u_1::@who({type = !gpm.variable_binding})}, id{"http://example.org/age"}, ?{@bgp_u_1::@age({type = !gpm.variable_binding})})
        %8 = gpm.relalg.triple_pattern %7 @graphs_u_1::@coffee(?{@bgp_u_1::@who}, id{"http://example.org/eats"}, id{"http://example.org/sushi"})
        tuples.return %8 : !tuples.tuplestream
      }
      %5 = gpm.left_join %2, %4  mapping: {@lj::@who({type = !gpm.variable_binding})=[@bgp::@who,@bgp_u_1::@who]} 
      %6 = relalg.materialize %5 [@lj::@who,@bgp_u_1::@age] => ["who", "age"] : !subop.local_table<[col1$0 : !db.string, col2$0 : !db.string], ["who", "age"]>
      relalg.query_return %6 : !subop.local_table<[col1$0 : !db.string, col2$0 : !db.string], ["who", "age"]>
    } -> !subop.local_table<[col1$0 : !db.string, col2$0 : !db.string], ["who", "age"]>
    subop.set_result 0 %0 : !subop.local_table<[col1$0 : !db.string, col2$0 : !db.string], ["who", "age"]>
    return
  }
}
