add_library(gengodb
    semantics/Identifiers.cpp
    semantics/RdfGraph.cpp
    semantics/Datatypes.cpp
    semantics/FuzzyTurtle.cpp
    catalog/CreateRdfGraphDef.cpp
    catalog/GraphCatalogEntry.cpp
    catalog/GraphNodeIndexCatalogEntry.cpp
    catalog/DatasetCatalogEntry.cpp
    catalog/MetaData.cpp
    execution/SparqlEngine.cpp )
target_link_libraries(gengodb PRIVATE MLIRSPARQLFrontend rdf4cpp::rdf4cpp LibXml2 runner scheduler)