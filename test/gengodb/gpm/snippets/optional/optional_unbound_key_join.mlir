module {
  func.func @main() {
    %0 = relalg.query (){
      %1 = gpm.relalg.named_graph column : @graphs::@coffee({type = !gpm.graph_ref<"coffee", "file://resources/ttl/coffee/coffee.ttl#rdf">})
      %2 = gpm.basic_graph_pattern %1 (%arg0: !tuples.tuplestream){
        %13 = gpm.relalg.triple_pattern %arg0 @graphs::@coffee(?{@bgp::@who({type = !gpm.variable_binding})}, id{"http://example.org/eats"}, ?{@bgp::@what({type = !gpm.variable_binding})})
        tuples.return %13 : !tuples.tuplestream
      }
      %3 = gpm.relalg.named_graph column : @graphs_u_1::@coffee({type = !gpm.graph_ref<"coffee", "file://resources/ttl/coffee/coffee.ttl#rdf">})
      %4 = gpm.basic_graph_pattern %3 (%arg0: !tuples.tuplestream){
        %13 = gpm.relalg.triple_pattern %arg0 @graphs_u_1::@coffee(?{@bgp_u_1::@who({type = !gpm.variable_binding})}, id{"http://example.org/age"}, ?{@bgp_u_1::@age({type = !gpm.variable_binding})})
        tuples.return %13 : !tuples.tuplestream
      }
      %5 = gpm.left_join %2, %4  mapping: {@lj::@who({type = !gpm.variable_binding})=[@bgp::@who,@bgp_u_1::@who]} 
      %6 = gpm.relalg.named_graph column : @graphs_u_2::@coffee({type = !gpm.graph_ref<"coffee", "file://resources/ttl/coffee/coffee.ttl#rdf">})
      %7 = gpm.basic_graph_pattern %6 (%arg0: !tuples.tuplestream){
        %13 = gpm.relalg.triple_pattern %arg0 @graphs_u_2::@coffee(?{@bgp_u_2::@who2({type = !gpm.variable_binding})}, id{"http://example.org/eats"}, ?{@bgp_u_2::@what2({type = !gpm.variable_binding})})
        tuples.return %13 : !tuples.tuplestream
      }
      %8 = gpm.join %5, %7  mapping: {}
      %9 = gpm.relalg.named_graph column : @graphs_u_3::@coffee({type = !gpm.graph_ref<"coffee", "file://resources/ttl/coffee/coffee.ttl#rdf">})
      %10 = gpm.basic_graph_pattern %9 (%arg0: !tuples.tuplestream){
        %13 = gpm.relalg.triple_pattern %arg0 @graphs_u_3::@coffee(?{@bgp_u_3::@who2({type = !gpm.variable_binding})}, id{"http://example.org/age"}, ?{@bgp_u_3::@age({type = !gpm.variable_binding})})
        tuples.return %13 : !tuples.tuplestream
      }
      %11 = gpm.left_join %8, %10  mapping: {@lj_u_1::@age({type = !gpm.variable_binding})=[@bgp_u_1::@age,@bgp_u_3::@age], @lj_u_1::@who2({type = !gpm.variable_binding})=[@bgp_u_2::@who2,@bgp_u_3::@who2]} 
      %12 = relalg.materialize %11 [@lj::@who,@bgp::@what,@lj_u_1::@age,@lj_u_1::@who2,@bgp_u_2::@what2] => ["who", "what", "age", "who2", "what2"] : !subop.local_table<[col1$0 : !db.string, col2$0 : !db.string, col3$0 : !db.string, col4$0 : !db.string, col5$0 : !db.string], ["who", "what", "age", "who2", "what2"]>
      relalg.query_return %12 : !subop.local_table<[col1$0 : !db.string, col2$0 : !db.string, col3$0 : !db.string, col4$0 : !db.string, col5$0 : !db.string], ["who", "what", "age", "who2", "what2"]>
    } -> !subop.local_table<[col1$0 : !db.string, col2$0 : !db.string, col3$0 : !db.string, col4$0 : !db.string, col5$0 : !db.string], ["who", "what", "age", "who2", "what2"]>
    subop.set_result 0 %0 : !subop.local_table<[col1$0 : !db.string, col2$0 : !db.string, col3$0 : !db.string, col4$0 : !db.string, col5$0 : !db.string], ["who", "what", "age", "who2", "what2"]>
    return
  }
}
