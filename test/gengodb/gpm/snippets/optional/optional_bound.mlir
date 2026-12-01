module {
  func.func @main() {
    %0 = relalg.query (){
      %1 = gpm.relalg.named_graph column : @graphs::@coffee({type = !gpm.graph_ref<"coffee", "file://resources/ttl/coffee/coffee.ttl#rdf">})
      %2 = gpm.basic_graph_pattern %1 (%arg0: !tuples.tuplestream){
        %7 = gpm.relalg.triple_pattern %arg0 @graphs::@coffee(?{@bgp::@person({type = !gpm.variable_binding})}, id{"http://example.org/eats"}, ?{@bgp::@food({type = !gpm.variable_binding})})
        tuples.return %7 : !tuples.tuplestream
      }
      %3 = gpm.relalg.named_graph column : @graphs_u_1::@coffee({type = !gpm.graph_ref<"coffee", "file://resources/ttl/coffee/coffee.ttl#rdf">})
      %4 = gpm.basic_graph_pattern %3 (%arg0: !tuples.tuplestream){
        %7 = gpm.relalg.triple_pattern %arg0 @graphs_u_1::@coffee(?{@bgp_u_1::@person({type = !gpm.variable_binding})}, id{"http://example.org/cup"}, ?{@bgp_u_1::@cup({type = !gpm.variable_binding})})
        tuples.return %7 : !tuples.tuplestream
      }
      %5 = gpm.left_join %2, %4  mapping: {@lj::@person({type = !gpm.variable_binding})=[@bgp::@person,@bgp_u_1::@person]} 
      %6 = relalg.materialize %5 [@lj::@person,@bgp::@food,@bgp_u_1::@cup] => ["person", "food", "cup"] : !subop.local_table<[col1$0 : !db.string, col2$0 : !db.string, col3$0 : !db.string], ["person", "food", "cup"]>
      relalg.query_return %6 : !subop.local_table<[col1$0 : !db.string, col2$0 : !db.string, col3$0 : !db.string], ["person", "food", "cup"]>
    } -> !subop.local_table<[col1$0 : !db.string, col2$0 : !db.string, col3$0 : !db.string], ["person", "food", "cup"]>
    subop.set_result 0 %0 : !subop.local_table<[col1$0 : !db.string, col2$0 : !db.string, col3$0 : !db.string], ["person", "food", "cup"]>
    return
  }
}
