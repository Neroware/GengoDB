set(SPARQL_GEN_OUTPUT_DIR ${CMAKE_BINARY_DIR}/include/gengodb/compiler/frontend/sparql/generated)
file(MAKE_DIRECTORY ${SPARQL_GEN_OUTPUT_DIR})

BISON_TARGET(sparql_parser ${CMAKE_CURRENT_SOURCE_DIR}/parser.y ${SPARQL_GEN_OUTPUT_DIR}/sparql_parser.cpp
        COMPILE_FLAGS "-Wall")
FLEX_TARGET(sparql_lexer ${CMAKE_CURRENT_SOURCE_DIR}/lexer.l ${SPARQL_GEN_OUTPUT_DIR}/sparql_lexer.cpp)
ADD_FLEX_BISON_DEPENDENCY(sparql_lexer sparql_parser)

add_library(MLIRSPARQLFrontend
        driver.cpp
        _ast_printer.cpp
        frontend_error.cpp
        bound_algebra.cpp
        sparql_context.cpp
        sparql_analyzer.cpp
        sparql_mlir_translator.cpp

        ${BISON_sparql_parser_OUTPUTS}
        ${FLEX_sparql_lexer_OUTPUTS}
)
target_include_directories(MLIRSPARQLFrontend PUBLIC ${CMAKE_SOURCE_DIR}/include ${CMAKE_BINARY_DIR}/include)

add_dependencies(MLIRSPARQLFrontend build_dialect_includes)
target_link_libraries(MLIRSPARQLFrontend PUBLIC rdf4cpp::rdf4cpp)
