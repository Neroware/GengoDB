#ifndef GENGODB_RUNTIME_RESOURCE_H
#define GENGODB_RUNTIME_RESOURCE_H

#include "gengodb/runtime/BuiltinGraphs.h"
#include "lingodb/runtime/helpers.h"

#include <cstdint>

namespace lingodb::runtime {

struct IRI {
    static VarLen32 toBracketed(VarLen32 iri);
    static int64_t hash(VarLen32 iri);
};

struct Resource {
    static int32_t nodeType(PropertyGraph::NodeEntry* ref);
};

} // namespace lingodb::runtime

#endif // GENGODB_RUNTIME_RESOURCE_H
