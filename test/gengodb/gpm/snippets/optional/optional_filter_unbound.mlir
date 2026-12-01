// FILTER over a variable that is only bound inside the OPTIONAL: ?age lives in a
// nullable column, so `gpm.get_binding` has to hand the Unspecified sentinel to
// `variant.cmp` for the tuples the optional pattern did not match. Comparing
// against Unspecified is null ("incomparable"), which drops exactly those tuples:
// bob (age 30) survives, steve (no ex:age triple) does not.
module {
  func.func @main() {
    %0 = relalg.query (){
      %1 = gpm.relalg.named_graph column : @graphs::@coffee({type = !gpm.graph_ref<"coffee", "file://resources/ttl/coffee/coffee.ttl#rdf">})
      %2 = gpm.basic_graph_pattern %1 (%arg0: !tuples.tuplestream){
        %8 = gpm.relalg.triple_pattern %arg0 @graphs::@coffee(?{@bgp::@who({type = !gpm.variable_binding})}, id{"http://example.org/eats"}, ?{@bgp::@what({type = !gpm.variable_binding})})
        tuples.return %8 : !tuples.tuplestream
      }
      %3 = gpm.relalg.named_graph column : @graphs_u_1::@coffee({type = !gpm.graph_ref<"coffee", "file://resources/ttl/coffee/coffee.ttl#rdf">})
      %4 = gpm.basic_graph_pattern %3 (%arg0: !tuples.tuplestream){
        %8 = gpm.relalg.triple_pattern %arg0 @graphs_u_1::@coffee(?{@bgp_u_1::@who({type = !gpm.variable_binding})}, id{"http://example.org/age"}, ?{@bgp_u_1::@age({type = !gpm.variable_binding})})
        tuples.return %8 : !tuples.tuplestream
      }
      %5 = gpm.left_join %2, %4  mapping: {@lj::@who({type = !gpm.variable_binding})=[@bgp::@who,@bgp_u_1::@who]} 
      %6 = gpm.filter %5 (%arg0: !tuples.tuple){
        %8 = tuples.getcol %arg0 @bgp_u_1::@age : !gpm.variable_binding
        %9 = gpm.get_binding %8  -> !variant.variant
        %c20_i64 = arith.constant 20 : i64
        %10 = variant.create_scalar %c20_i64 : i64
        %11 = variant.cmp gt %9, %10 -> !db.nullable<i1>
        tuples.return %11 : !db.nullable<i1>
      }
      %7 = relalg.materialize %6 [@lj::@who,@bgp::@what] => ["who", "what"] : !subop.local_table<[col1$0 : !db.string, col2$0 : !db.string], ["who", "what"]>
      relalg.query_return %7 : !subop.local_table<[col1$0 : !db.string, col2$0 : !db.string], ["who", "what"]>
    } -> !subop.local_table<[col1$0 : !db.string, col2$0 : !db.string], ["who", "what"]>
    subop.set_result 0 %0 : !subop.local_table<[col1$0 : !db.string, col2$0 : !db.string], ["who", "what"]>
    return
  }
}
