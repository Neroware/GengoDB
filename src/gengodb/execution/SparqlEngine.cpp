#include "gengodb/execution/SparqlEngine.h"

#include "lingodb/execution/Execution.h"
#include "lingodb/scheduler/Scheduler.h"

#include "gengodb/compiler/frontend/sparql/driver.h"
#include "gengodb/compiler/frontend/sparql/frontend_error.h"
#include "gengodb/compiler/frontend/sparql/sparql_analyzer.h"
#include "gengodb/compiler/frontend/sparql/sparql_mlir_translator.h"
#include "gengodb/compiler/frontend/sparql/term_resolver.h"

#include "gengodb/catalog/CreateRdfGraphDef.h"
#include "gengodb/catalog/DatasetCatalogEntry.h"
#include "gengodb/catalog/GraphCatalogEntry.h"
#include "gengodb/catalog/GraphNodeIndexCatalogEntry.h"
#include "gengodb/runtime/GraphData.h"
#include "gengodb/semantics/RdfFileFormat.h"

#include <filesystem>
#include <iostream>
#include <map>
#include <regex>

using namespace lingodb;
using namespace gengodb::catalog;
using namespace gengodb::semantics;

namespace gengodb::execution {

namespace {
namespace fs = std::filesystem;

const std::regex& loadStatementRegex() {
   static const std::regex re(R"(^LOAD\s*<([^>]+)>\s*INTO\s+GRAPH\s*<([^>]+)>$)", std::regex::icase);
   return re;
}

const std::string& settingsNamespace() {
   static const std::string ns = "gengodb://sparql/settings/";
   return ns;
}

std::map<std::string, std::string> extractPrefixes(const std::string& stmt) {
   static const std::regex re(R"(PREFIX\s+([A-Za-z_][\w-]*)?\s*:\s*<([^>]*)>)", std::regex::icase);
   std::map<std::string, std::string> prefixes;
   for (auto it = std::sregex_iterator(stmt.begin(), stmt.end(), re); it != std::sregex_iterator(); ++it)
      prefixes[(*it)[1].str()] = (*it)[2].str();
   return prefixes;
}

bool hasSettingsDirective(const std::string& stmt, const std::string& localName, const std::optional<std::string>& label) {
   std::string pattern = "<" + settingsNamespace() + localName + ">\\s+true\\b";
   if (label) pattern += "|\\b" + *label + ":" + localName + "\\s+true\\b";
   std::regex re(pattern, std::regex::icase);
   return std::regex_search(stmt, re);
}

bool hasDatasetSettingsDirective(const std::string& stmt, const std::optional<std::string>& label) {
   const std::string names = "(dataset|namedGraph|activeDataset)";
   std::string pattern = "<" + settingsNamespace() + names + ">";
   if (label) pattern += "|\\b" + *label + ":" + names + "\\b";
   return std::regex_search(stmt, std::regex(pattern));
}

std::optional<std::string> settingsDirectiveIri(const std::string& stmt, const std::string& localName, const std::optional<std::string>& label) {
   std::string pattern = "<" + settingsNamespace() + localName + ">\\s*<([^>]+)>";
   if (label) pattern += "|\\b" + *label + ":" + localName + "\\s*<([^>]+)>";
   std::regex re(pattern, std::regex::icase);
   std::smatch m;
   if (!std::regex_search(stmt, m, re)) return std::nullopt;
   return m[1].matched ? m[1].str() : m[2].str();
}

std::optional<int32_t> settingsDirectiveInt(const std::string& stmt, const std::string& localName, const std::optional<std::string>& label) {
   std::string pattern = "<" + settingsNamespace() + localName + ">\\s*(\\d+)";
   if (label) pattern += "|\\b" + *label + ":" + localName + "\\s*(\\d+)";
   std::regex re(pattern, std::regex::icase);
   std::smatch m;
   if (!std::regex_search(stmt, m, re)) return std::nullopt;
   return std::stoi(m[1].matched ? m[1].str() : m[2].str());
}

gengodb::sparql::DatasetEnvironment activeDataset(Catalog& catalog, const std::string& defaultGraph = gengodb::sparql::kDefaultRdfGraph) {
   gengodb::sparql::DatasetEnvironment environment;
   environment.defaultGraph = defaultGraph;
   environment.loadedGraphs.emplace();
   for (const auto& graph : catalog.getAllTypedEntries<RDFGraphCatalogEntry>()) {
      std::string iri(graph->getIri().identifier());
      environment.loadedGraphs->emplace(iri, graph->getName());
      environment.visibleGraphs.insert(iri);
   }
   environment.namedGraphs = environment.visibleGraphs;
   auto entry = catalog.getTypedEntry<DatasetCatalogEntry>(DatasetCatalogEntry::ENTRY_NAME);
   if (entry && (*entry)->activeDataset) {
      const auto& named = (*entry)->datasets.at(*(*entry)->activeDataset);
      environment.namedGraphs = std::set<std::string>(named.begin(), named.end());
      environment.visibleGraphs.clear();
      for (const auto& [dataset, graphs] : (*entry)->datasets) environment.visibleGraphs.insert(graphs.begin(), graphs.end());
   }
   return environment;
}

void applyDatasets(Catalog& catalog, const std::string& stmt) {
   namespace ast = gengodb::sparql::ast;
   gengodb::sparql::SparqlDriver driver;
   driver.parse(stmt, false);
   gengodb::sparql::TermResolver terms(driver.result->prologue.get());
   std::set<std::string> declared, defaults;
   std::vector<std::pair<std::string, std::string>> namedGraphs;
   if (driver.result->where) {
      for (const auto& element : driver.result->where->elements) {
         if (element->patternType != ast::GraphPatternType::TRIPLES_BLOCK) throw std::runtime_error("dataset settings must be plain triples");
         for (const auto& triple : static_cast<const ast::TriplesBlock&>(*element).triples) {
            if (!triple->predicate || !terms.isIri(*triple->predicate)) continue;
            const std::string predicate = terms.resolveIri(*triple->predicate);
            if (predicate == settingsNamespace() + "dataset") declared.insert(terms.resolveIri(*triple->object));
            if (predicate == settingsNamespace() + "activeDataset") defaults.insert(terms.resolveIri(*triple->object));
            if (predicate == settingsNamespace() + "namedGraph") namedGraphs.emplace_back(terms.resolveIri(*triple->subject), terms.resolveIri(*triple->object));
         }
      }
   }
   auto entry = std::make_shared<DatasetCatalogEntry>();
   if (auto existing = catalog.getTypedEntry<DatasetCatalogEntry>(DatasetCatalogEntry::ENTRY_NAME)) {
      entry->datasets = (*existing)->datasets;
      entry->activeDataset = (*existing)->activeDataset;
   }
   const auto loadedGraphs = *activeDataset(catalog).loadedGraphs;
   for (const auto& dataset : declared) entry->datasets[dataset].clear();
   for (const auto& [dataset, graph] : namedGraphs) {
      if (!declared.contains(dataset)) throw std::runtime_error("db:namedGraph: dataset <" + dataset + "> is not declared with db:dataset");
      if (!loadedGraphs.contains(graph)) throw std::runtime_error("db:namedGraph: graph <" + graph + "> is not loaded");
      entry->datasets[dataset].push_back(graph);
   }
   if (defaults.size() > 1) throw std::runtime_error("db:activeDataset: only one default dataset is allowed");
   if (!defaults.empty()) {
      entry->activeDataset = *defaults.begin();
      if (!entry->datasets.contains(*entry->activeDataset)) throw std::runtime_error("db:activeDataset: unknown dataset <" + *entry->activeDataset + ">");
   }
   catalog.insertEntry(entry, true);
   std::cout << "Registered " << declared.size() << " dataset(s), active dataset: " << (entry->activeDataset ? "<" + *entry->activeDataset + ">" : "none") << "." << std::endl;
}
} // namespace

std::string trim(const std::string& s) {
   auto b = s.find_first_not_of(" \t\r\n");
   if (b == std::string::npos) return "";
   auto e = s.find_last_not_of(" \t\r\n");
   return s.substr(b, e - b + 1);
}

std::vector<std::string> StatementAccumulator::feed(const std::string& chunk) {
   std::vector<std::string> out;
   for (size_t i = 0; i < chunk.size(); i++) {
      char c = chunk[i];
      if (inIri) {
         buf += c;
         if (c == '>') inIri = false;
         continue;
      }
      if (inStr) {
         buf += c;
         if (c == '\\' && i + 1 < chunk.size()) { buf += chunk[++i]; continue; }
         if (c == strDelim) inStr = false;
         continue;
      }
      if (c == '#') {
         while (i < chunk.size() && chunk[i] != '\n') i++;
         if (i < chunk.size()) buf += '\n';
         continue;
      }
      if (c == '<') { inIri = true; buf += c; continue; }
      if (c == '"' || c == '\'') { inStr = true; strDelim = c; buf += c; continue; }
      if (c == '{') { depth++; buf += c; continue; }
      if (c == '}') { depth--; buf += c; continue; }
      if (c == ';' && depth <= 0) {
         out.push_back(buf);
         buf.clear();
         continue;
      }
      buf += c;
   }
   return out;
}

bool StatementAccumulator::hasPending() const {
   return buf.find_first_not_of(" \t\r\n") != std::string::npos;
}

void handleLoad(EngineState& state, const std::string& sourceIri, const std::string& graphIri) {
   auto endsWith = [&](const std::string& ext) {
      return sourceIri.size() >= ext.size() && sourceIri.compare(sourceIri.size() - ext.size(), ext.size(), ext) == 0;
   };
   RDFFileFormat format;
   if (endsWith(".ttl")) format = RDFFileFormat::TURTLE;
   else if (endsWith(".fttl")) format = RDFFileFormat::FUZZY_TURTLE;
   else throw std::runtime_error("LOAD: only Turtle (.ttl) and Fuzzy-Turtle (.fttl) sources are supported for now: <" + sourceIri + ">");
   const std::string ttlExt = getRDFFileExtension(format);
   if (sourceIri.rfind("file://", 0) != 0)
      throw std::runtime_error("LOAD: only file:// source IRIs are supported for now: <" + sourceIri + ">");

   std::string name = gengodb::sparql::uriAlias(graphIri);
   std::string filename = gengodb::sparql::uriAlias(sourceIri);
   if (name == gengodb::sparql::uriAlias(runtime::kEmptyRdfGraph))
      throw std::runtime_error("LOAD: the graph name '" + name + "' is reserved for the empty graph");

   std::string expectedPath = state.dbDir + filename + ttlExt;
   if (!fs::exists(expectedPath))
      throw std::runtime_error("LOAD: expected RDF file at '" + expectedPath + "' (derived from GRAPH <" + sourceIri + ">) but it was not found");

   auto& catalog = *state.session->getCatalog();
   if (auto existing = catalog.getTypedEntry<RDFGraphCatalogEntry>(name)) {
      auto entry = existing.value();
      if (entry->getFormat() != RDFFileFormat::BINARY) entry->ensureFullyLoaded();
      state.loadedGraphs.push_back({entry->getName(), &entry->getGraph()});
      std::cout << "Graph <" << graphIri << "> already loaded as '" << name << "'." << std::endl;
      return;
   }

   CreateRdfGraphDef def{name, rdf4cpp::IRI{graphIri}, format, filename,
      state.nodeCapacity, state.relCapacity, state.propCapacity};
   auto graphEntry = RDFGraphCatalogEntry::createFromCreateRdfGraphDef(def);
   catalog.insertEntry(graphEntry);
   graphEntry->ensureFullyLoaded();
   state.loadedGraphs.push_back({graphEntry->getName(), &graphEntry->getGraph()});
   std::cout << "Loaded <" << sourceIri << "> into graph '" << name << "' (<" << graphIri << ">)." << std::endl;
}

std::optional<SettingsDirectives> detectSettingsDirectives(const std::string& stmt) {
   std::optional<std::string> label;
   for (auto& [l, iri] : extractPrefixes(stmt)) {
      if (iri == settingsNamespace()) { label = l; break; }
   }
   SettingsDirectives directives{
      hasSettingsDirective(stmt, "persists", label),
      hasSettingsDirective(stmt, "initialize", label),
      settingsDirectiveIri(stmt, "defaultGraph", label),
      settingsDirectiveInt(stmt, "capacity", label),
      settingsDirectiveInt(stmt, "nodeCapacity", label),
      settingsDirectiveInt(stmt, "edgeCapacity", label),
      settingsDirectiveInt(stmt, "propCapacity", label),
      hasDatasetSettingsDirective(stmt, label) ? std::optional(stmt) : std::nullopt};
   if (!directives.persists && !directives.initialize && !directives.defaultGraph && !directives.capacity &&
      !directives.nodeCapacity && !directives.relCapacity && !directives.propCapacity && !directives.datasets) return std::nullopt;
   return directives;
}

void handleSettings(EngineState& state, const SettingsDirectives& directives) {
   if (directives.datasets) applyDatasets(*state.session->getCatalog(), *directives.datasets);
   if (directives.capacity) {
      if (*directives.capacity <= 0) throw std::runtime_error("capacity must be a positive integer");
      state.nodeCapacity = state.relCapacity = state.propCapacity = *directives.capacity;
      std::cout << "Graph storage capacity set to " << *directives.capacity << " nodes/relationships/properties." << std::endl;
   }
   if (directives.nodeCapacity) {
      if (*directives.nodeCapacity <= 0) throw std::runtime_error("nodeCapacity must be a positive integer");
      state.nodeCapacity = *directives.nodeCapacity;
      std::cout << "Graph node storage capacity set to " << state.nodeCapacity << "." << std::endl;
   }
   if (directives.relCapacity) {
      if (*directives.relCapacity <= 0) throw std::runtime_error("edgeCapacity must be a positive integer");
      state.relCapacity = *directives.relCapacity;
      std::cout << "Graph edge storage capacity set to " << state.relCapacity << "." << std::endl;
   }
   if (directives.propCapacity) {
      if (*directives.propCapacity <= 0) throw std::runtime_error("propCapacity must be a positive integer");
      state.propCapacity = *directives.propCapacity;
      std::cout << "Graph property storage capacity set to " << state.propCapacity << "." << std::endl;
   }
   if (directives.initialize) {
      auto indexEntry = GraphNodeIndexCatalogEntry::build(state.loadedGraphs);
      state.session->getCatalog()->insertEntry(indexEntry, /*replace=*/true);
      std::cout << "Rebuilt graph node index over " << state.loadedGraphs.size() << " graph(s)." << std::endl;
   }
   if (directives.persists) {
      state.session->getCatalog()->setShouldPersist(true);
      state.session->getCatalog()->persist();
      std::cout << "Persisted catalog to disk." << std::endl;
      std::vector<std::string> names;
      for (auto& [name, graph] : state.loadedGraphs) names.push_back(name);
      state.session = runtime::Session::createSession(state.dbDir, /*eagerLoading=*/true);
      state.loadedGraphs.clear();
      for (auto& name : names) {
         if (auto entry = state.session->getCatalog()->getTypedEntry<RDFGraphCatalogEntry>(name))
            state.loadedGraphs.push_back({name, &entry.value()->getGraph()});
      }
   }
   if (directives.defaultGraph) {
      state.defaultGraph = *directives.defaultGraph;
      std::cout << "Default graph set to <" << state.defaultGraph << ">." << std::endl;
   }
}

StatementKind classifyStatement(const std::string& rawStmt) {
   std::string stmt = trim(rawStmt);
   std::smatch m;
   if (std::regex_match(stmt, m, loadStatementRegex())) return StatementKind::Load;
   if (detectSettingsDirectives(stmt)) return StatementKind::Settings;
   return StatementKind::Query;
}

std::shared_ptr<lingodb::execution::Error> handleQuery(
   EngineState& state,
   const std::string& stmt,
   const gengodb::sparql::DatasetRequest& datasetRequest,
   std::unique_ptr<lingodb::execution::ResultProcessor> resultProcessor,
   bool exitOnError,
   bool throwOnError) {
   std::string mlirText;
   try {
      auto environment = activeDataset(*state.session->getCatalog(), state.defaultGraph);
      environment.request = datasetRequest;
      mlirText = gengodb::sparql::translateSparqlToGpmString(stmt, environment);
   } catch (const gengodb::sparql::SparqlUnsupportedError& e) {
      if (throwOnError) throw;
      std::cerr << "Error translating SPARQL: " << e.what() << std::endl;
      return nullptr;
   } catch (const std::exception& e) {
      if (throwOnError) throw std::runtime_error(std::string("Error translating SPARQL: ") + e.what());
      std::cerr << "Error translating SPARQL: " << e.what() << std::endl;
      return nullptr;
   }
   auto queryExecutionConfig = lingodb::execution::createQueryExecutionConfig(lingodb::execution::getExecutionMode(), false);
   if (resultProcessor) queryExecutionConfig->resultProcessor = std::move(resultProcessor);
   auto executer = lingodb::execution::QueryExecuter::createDefaultExecuter(std::move(queryExecutionConfig), *state.session);
   executer->fromData(mlirText);
   executer->setExitOnError(exitOnError);
   std::shared_ptr<lingodb::execution::Error> errorPtr = executer->getError();
   scheduler::awaitEntryTask(std::make_unique<lingodb::execution::QueryExecutionTask>(std::move(executer)));
   if (throwOnError && errorPtr && *errorPtr) {
      throw std::runtime_error(errorPtr->getMessage());
   }
   return errorPtr;
}

std::shared_ptr<lingodb::execution::Error> handleStatement(
   EngineState& state,
   const std::string& rawStmt,
   const gengodb::sparql::DatasetRequest& datasetRequest,
   std::unique_ptr<lingodb::execution::ResultProcessor> resultProcessor,
   bool exitOnError,
   bool throwOnError) {
   std::string stmt = trim(rawStmt);
   if (stmt.empty()) return nullptr;

   std::smatch m;
   if (std::regex_match(stmt, m, loadStatementRegex())) {
      try {
         handleLoad(state, m[1].str(), m[2].str());
      } catch (const std::exception& e) {
         if (throwOnError) throw;
         std::cerr << "Error: " << e.what() << std::endl;
      }
      return nullptr;
   }

   if (auto directives = detectSettingsDirectives(stmt)) {
      try {
         handleSettings(state, *directives);
      } catch (const std::exception& e) {
         if (throwOnError) throw;
         std::cerr << "Error: " << e.what() << std::endl;
      }
      return nullptr;
   }

   return handleQuery(state, stmt, datasetRequest, std::move(resultProcessor), exitOnError, throwOnError);
}

} // namespace gengodb::execution
