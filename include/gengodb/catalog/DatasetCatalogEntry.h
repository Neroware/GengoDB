#ifndef GENGODB_DATASETCATALOGENTRY_H
#define GENGODB_DATASETCATALOGENTRY_H

#include "lingodb/catalog/Catalog.h"

#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace gengodb::catalog {
using namespace lingodb::catalog;

class DatasetCatalogEntry : public CatalogEntry {
    public:
    static constexpr const char* ENTRY_NAME = "__gengodb_datasets__";
    static constexpr std::array<CatalogEntryType, 1> entryTypes = {CatalogEntryType::GENGODB_DATASET_ENTRY};

    // dataset IRI -> named graph IRIs
    std::unordered_map<std::string, std::vector<std::string>> datasets;
    // active dataset IRI
    std::optional<std::string> activeDataset;

    DatasetCatalogEntry() : CatalogEntry(CatalogEntryType::GENGODB_DATASET_ENTRY) {}

    std::string getName() override { return ENTRY_NAME; }
    void serializeEntry(lingodb::utility::Serializer& serializer) const override;
    static std::shared_ptr<DatasetCatalogEntry> deserialize(lingodb::utility::Deserializer& deserializer);
};
} // namespace gengodb::catalog

#endif // GENGODB_DATASETCATALOGENTRY_H
