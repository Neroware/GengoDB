#ifndef GENGODB_RUNTIME_RESOURCE_H
#define GENGODB_RUNTIME_RESOURCE_H

#include "lingodb/runtime/helpers.h"

#include <cstdint>

namespace lingodb::runtime {

struct IRI {
    static VarLen32 toBracketed(VarLen32 iri);
    static int64_t hash(VarLen32 iri);
};

} // namespace lingodb::runtime

#endif // GENGODB_RUNTIME_RESOURCE_H
