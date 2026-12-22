#include "gengodb/catalog/DatasetCatalogEntry.h"

#include "lingodb/utility/Serialization.h"

namespace gengodb::catalog {

void DatasetCatalogEntry::serializeEntry(lingodb::utility::Serializer& serializer) const {
    serializer.writeProperty(2, datasets);
    serializer.writeProperty(3, activeDataset);
}
std::shared_ptr<DatasetCatalogEntry> DatasetCatalogEntry::deserialize(lingodb::utility::Deserializer& deserializer) {
    auto entry = std::make_shared<DatasetCatalogEntry>();
    entry->datasets = deserializer.readProperty<std::unordered_map<std::string, std::vector<std::string>>>(2);
    entry->activeDataset = deserializer.readProperty<std::optional<std::string>>(3);
    return entry;
}

} // namespace gengodb::catalog
