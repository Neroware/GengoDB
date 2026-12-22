#ifndef GENGODB_COMPILER_FRONTEND_SPARQL_DATASET_H
#define GENGODB_COMPILER_FRONTEND_SPARQL_DATASET_H

#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace gengodb::sparql {

inline constexpr const char* kDefaultRdfGraph = "gengodb://sparql/settings/defaultGraph#rdf";

struct DatasetRequest {
   std::vector<std::string> defaultGraphs;
   std::vector<std::string> namedGraphs;
};
struct DatasetEnvironment {
   std::optional<std::map<std::string, std::string>> loadedGraphs;
   std::string defaultGraph = kDefaultRdfGraph;
   std::optional<std::set<std::string>> namedGraphs;
   std::set<std::string> visibleGraphs;
   DatasetRequest request;
};

} // namespace gengodb::sparql

#endif // GENGODB_COMPILER_FRONTEND_SPARQL_DATASET_H
