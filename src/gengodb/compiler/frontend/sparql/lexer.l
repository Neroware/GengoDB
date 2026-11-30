%{ /* -*- C++ -*- */
// SPARQL 1.1 query scanner

// Terminals follow the SPARQL 1.1 Query grammar (§19.8, rules [139]-[173]). Differences to the SQL scanner:
//  - all flex symbols are prefixed `sparql_yy` (%option prefix), so both scanners can be linked into one binary;
//  - keywords are case-insensitive one by one via (?i:...) instead of %option caseless, because the keyword `a`
//    is case-sensitive;
//  - non-ASCII bytes are accepted as PN_CHARS_BASE (a byte-level approximation of the spec's Unicode ranges).

#include "gengodb/compiler/frontend/sparql/driver.h"
#include "gengodb/compiler/frontend/sparql/frontend_error.h"

#include <cstdio>
#include <string>
%}

%%

%%