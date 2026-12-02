module {
  func.func @main() {
    %0 = relalg.query (){
      %1 = gpm.relalg.named_graph column : @graphs::@coffee({type = !gpm.graph_ref<"coffee", "file://resources/ttl/coffee/coffee.ttl#rdf">})
      %2 = gpm.basic_graph_pattern %1 (%arg0: !tuples.tuplestream){
        %10 = gpm.relalg.triple_pattern %arg0 @graphs::@coffee(?{@bgp::@person({type = !gpm.variable_binding})}, id{"http://example.org/eats"}, ?{@bgp::@food({type = !gpm.variable_binding})})
        tuples.return %10 : !tuples.tuplestream
      }
      %3 = gpm.relalg.named_graph column : @graphs_u_1::@coffee({type = !gpm.graph_ref<"coffee", "file://resources/ttl/coffee/coffee.ttl#rdf">})
      %4 = gpm.basic_graph_pattern %3 (%arg0: !tuples.tuplestream){
        %10 = gpm.relalg.triple_pattern %arg0 @graphs_u_1::@coffee(?{@bgp_u_1::@person({type = !gpm.variable_binding})}, id{"http://example.org/cup"}, ?{@bgp_u_1::@cup({type = !gpm.variable_binding})})
        tuples.return %10 : !tuples.tuplestream
      }
      %5 = gpm.left_join %2, %4  mapping: {@lj::@person({type = !gpm.variable_binding})=[@bgp::@person,@bgp_u_1::@person]} 
      %6 = gpm.relalg.named_graph column : @graphs_u_2::@coffee({type = !gpm.graph_ref<"coffee", "file://resources/ttl/coffee/coffee.ttl#rdf">})
      %7 = gpm.basic_graph_pattern %6 (%arg0: !tuples.tuplestream){
        %10 = gpm.relalg.triple_pattern %arg0 @graphs_u_2::@coffee(?{@bgp_u_2::@cup({type = !gpm.variable_binding})}, id{"http://example.org/drinks"}, ?{@bgp_u_2::@drink({type = !gpm.variable_binding})})
        tuples.return %10 : !tuples.tuplestream
      }
      %8 = gpm.left_join %5, %7  mapping: {@lj_u_1::@cup({type = !gpm.variable_binding})=[@bgp_u_1::@cup,@bgp_u_2::@cup]} 
      %9 = relalg.materialize %8 [@lj::@person,@bgp::@food,@lj_u_1::@cup,@bgp_u_2::@drink] => ["person", "food", "cup", "drink"] : !subop.local_table<[col1$0 : !db.string, col2$0 : !db.string, col3$0 : !db.string, col4$0 : !db.string], ["person", "food", "cup", "drink"]>
      relalg.query_return %9 : !subop.local_table<[col1$0 : !db.string, col2$0 : !db.string, col3$0 : !db.string, col4$0 : !db.string], ["person", "food", "cup", "drink"]>
    } -> !subop.local_table<[col1$0 : !db.string, col2$0 : !db.string, col3$0 : !db.string, col4$0 : !db.string], ["person", "food", "cup", "drink"]>
    subop.set_result 0 %0 : !subop.local_table<[col1$0 : !db.string, col2$0 : !db.string, col3$0 : !db.string, col4$0 : !db.string], ["person", "food", "cup", "drink"]>
    return
  }
}
