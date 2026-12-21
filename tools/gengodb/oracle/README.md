# GPM / SPARQL result oracle

Simple Python oracle built around `rdflib`. This directory adds a result-correctness
check both for the GPM MLIR snippets under `test/gengodb/gpm/snippets/` and for the
real `.sparql` query files under `resources/sparql/`, run against `resources/ttl/`.

## Overview

- `gpm_queries.py` — a hand-written standard-SPARQL translation of each GPM MLIR snippet's query
- `generate_golden.py` — needs `pip install rdflib`. Runs each translated query through rdflib (an independent SPARQL engine) against `coffee.ttl` and writes the result as a JSON fixture under `golden/`. Only needs to be re-run by hand if `coffee.ttl` or a snippet's semantics change.
- `generate_sparql_golden.py` — needs `pip install rdflib`. Runs the *actual* `.sparql` query text under `resources/sparql/coffee/` (grouped into subdirectories `agg/`, `bind/`, `join/`, `path/`, `union/`, `misc/`) and `resources/sparql/bsbm/` (unmodified, no hand-translation) through rdflib against `coffee.ttl` / `product.ttl` respectively, and writes fixtures under `golden/`. Coffee queries wrap their pattern in a `GRAPH <file://...#rdf>` block, so `coffee.ttl` is loaded into an rdflib `Dataset` under that exact graph IRI; bsbm queries have no `GRAPH` clause and are run against a plain `rdflib.Graph`. Skips `bsbm/12.sparql` (`CONSTRUCT`, not implemented by `run-sparql`). `DESCRIBE` queries are compared as a `(subject, predicate, object)` table, see [DESCRIBE](#describe) below.
- `generate_fuzzy_golden.py` — needs `pip install rdflib`. Fixtures for the fuzzy `TRUTH ... OF` queries (`resources/sparql/coffee-fuzzy/`, `coffee/misc/truth_crisp.sparql`), which rdflib cannot parse: each query is translated by hand to standard SPARQL over a reified graph that carries the truth degrees. A new query there needs a translation in this script.
- `rdflib_golden.py` — shared helpers (`term_key`, `normalize_rows`, `write_golden`) used by both generator scripts to turn rdflib query results into the same typed-JSON fixture shape.
- `oracle_lib.py` / `check_result.py` — stdlib-only. Parse the pipe-table `run-mlir`/`run-sparql` prints on stdout into typed cells (IRI / blank node / literal, with numeric datatypes compared by value, not lexical form) and compare them against a `golden/*.json` fixture as **multisets of rows**, allowing a consistent relabeling of blank nodes (their labels are arbitrary; the fixture and LingoDB's blank node labels don't need to match, just play the same structural role).
- `mlir-oracle.sh` / `sparql-oracle.sh` — invoke `check_result.py` automatically for any snippet/query that has a matching `golden/<category>__<name>.json` file (name includes the `.mlir`/`.sparql` extension; for `.sparql` queries the key is the path relative to `resources/sparql/` with `/` → `__`, e.g. `coffee/agg/agg_sample.sparql` → `coffee__agg__agg_sample.sparql.json`), in addition to their existing crash check. A snippet/query can now fail two ways: `FAIL` (non-zero exit / crash) or `MISMATCH` (ran fine, wrong rows). Each takes one directory (plus a matching ttl-dir) at a time; `sparql-oracle.sh` also descends into its subdirectories, skipping any named `errors/` (expected-failure queries).
- `all-oracle.sh` — the "run everything" entry point. Auto-discovers every leaf directory under `test/gengodb/` holding `.mlir` files and every dataset directory under `resources/sparql/`, runs both oracles over all of them, and prints an aggregate pass/fail/mismatch total (exit code = total failures across every directory).

### GROUP_CONCAT and engine-defined order

GROUP_CONCAT's element order is engine-defined, so a `.sparql` file can mark a projected
GROUP_CONCAT column as order-insensitive:

```
# oracle: unordered-concat ?nicks " "
```

`generate_sparql_golden.py` then writes the fixture as
`{"rows": [...], "unordered_concat": [[column, separator], ...]}` (instead of a bare row list),
and `check_result.py` splits that column by the separator and sorts it on both sides before
comparing. Avoid `|` in separators: it collides with the pipe-table `run-sparql` prints.

(Engine note: GROUP_CONCAT re-copies the accumulated string on every step, so a group of n
values costs O(n²) bytes of arena memory. Fine for test-sized groups; revisit before
concatenating very large groups.)

### DESCRIBE

`run-sparql` implements `DESCRIBE` as a frontend rewrite (`Parser::parseDescribe` in
`include/gengodb/compiler/frontend/SparqlMLIRTranslator.h`) to
`SELECT DISTINCT ?subject ?predicate ?object`, returning only **rule 1** of the Concise
Bounded Description: the outgoing triples of each described resource, read from the default
graph. No blank node closure (rule 2) and no reifications (rule 3), since both need recursion.
rdflib's `DESCRIBE` returns the full CBD, so `generate_sparql_golden.py` swaps `Graph.cbd` for a
rule-1-only version while rdflib still picks the described resources. rdflib 7.x crashes on
`DESCRIBE *`; such a query names the variables the oracle should use instead:

```
# oracle: describe-star ?p ?x
```

Test queries live in `resources/sparql/bsbm/describe/`. Not supported on `DESCRIBE` yet:
`GROUP BY`/`HAVING`/`ORDER BY`/`LIMIT`/`OFFSET` (they would need a subquery).

Two of them currently `FAIL` on engine bugs that the rewrite exposes (both reproduce with a plain
`SELECT`, see the comments in the query files):

- `describe/describe_multi.sparql`: a UNION with three branches, two of which join a nested group
  with a triple pattern, fails in `SubOpToControlFlow` (`subop.nested_map ... Could not resolve
  column reference @bindings::@s`). Two branches work. Minimal:
  `SELECT * WHERE { { r:Review2 ?p ?o } UNION { { r:Review1 rev:reviewer ?x } ?x ?p ?o } UNION { { r:Review1 bsbm:reviewFor ?x } ?x ?p ?o } }`
- `describe/describe_union_partial.sparql`: a FILTER over a UNION that references a variable bound
  in only one branch aborts (`DenseMap::at failed due to a missing key`). The same FILTER over an
  OPTIONAL works. Minimal:
  `SELECT * WHERE { { { r:Review1 rev:reviewer ?a } UNION { r:Review2 bsbm:reviewFor ?x } } FILTER(?x = ?x) }`

### Queries without an rdflib fixture

`generate_sparql_golden.py`'s `SKIP_RDFLIB` lists queries where rdflib 7.x can't serve as
the oracle; `sparql-oracle.sh` only crash-checks them. Their expected results are written
in the query file's header comment.

- `coffee/agg/agg_expr_arg_error.sparql` — rdflib crashes on SUM over an argument expression
  that errors for some rows, and its COUNT counts errors. GengoDB follows the spec instead:
  COUNT/MIN/MAX/SAMPLE/GROUP_CONCAT skip errors, and an error poisons SUM/AVG (unbound result).
- `coffee/agg/agg_group_by_expr_noalias.sparql` — rdflib crashes on an unaliased GROUP BY
  expression such as `GROUP BY (?v * 0)`.
- `coffee/agg/agg_computed_alias_chain.sparql` — rdflib leaves `(?c * 2 AS ?d)` unbound when
  `?c` is an aggregate alias defined earlier in the same SELECT. Per spec, SELECT
  expressions are evaluated left to right.

## Regenerating the fixtures

```
pip install rdflib
python3 tools/gengodb/oracle/generate_golden.py         # GPM MLIR snippets
python3 tools/gengodb/oracle/generate_sparql_golden.py   # resources/sparql/{coffee,bsbm}
python3 tools/gengodb/oracle/generate_fuzzy_golden.py    # TRUTH OF queries
```

## Known mismatches (as of the rz/main verification pass, 2026-08-24)

No GPM snippet currently reports `MISMATCH`.

- `filter/filter_iri_neq.mlir` (fixed) — comparing an IRI constant with `!=` against an RDF term of a different kind (blank node, or a string-typed literal) used to evaluate to NULL and silently exclude the row. `variant.cmp` now follows SPARQL RDFterm-equal for IRI/blank node vs. literal and IRI vs. blank node: `=` is false, `!=` is true, ordering operators remain a type error (NULL).

`optional/optional_unbound_key_join.mlir` was initially flagged as a second
mismatch (a stale value supposedly leaking across two independent `OPTIONAL`
blocks reusing a variable), but that did not reproduce on repeat runs — the
snippet consistently matches the golden fixture. Treat that as a retracted
false positive from the verification session, not a real bug, unless it
recurs.

`sparql-oracle.sh resources/sparql/coffee resources/ttl/coffee` reports one `MISMATCH`:

- `coffee/misc/triangles.sparql` — the query dedupes triangle permutations via
  `FILTER(... && ?a < ?b && ?a < ?c && ?b < ?c)`, an ordering comparison between IRIs.
  Per the SPARQL spec, `<` is only defined between same-typed numerics/strings/booleans/
  dateTimes — comparing IRIs with it is a type error, so a spec-strict engine (rdflib
  included) excludes every row and the golden fixture is `0` rows. LingoDB instead
  returns `1` row (the `ex:a`/`ex:b`/`ex:c` triangle), i.e. it evaluates `<` between IRIs
  as a lexicographic string comparison. This may be a deliberate, useful extension
  (it's exactly the standard idiom for deduping cyclic patterns) rather than a bug —
  worth a decision on whether to special-case the oracle for it (e.g. rewrite the
  reference query to `STR(?a) < STR(?b)`, which is spec-legal and gives the same
  answer) or to treat it as intentionally-undefined behavior that just needs
  documenting. Flagging rather than picking one, since it changes what "correct" means
  for every future IRI-ordering query, not just this one.

`sparql-oracle.sh resources/sparql/bsbm resources/ttl/bsbm` reports three `MISMATCH`
(plus three separate, unrelated `FAIL`s below), all one root cause:

- `bsbm/7.sparql`, `bsbm/10.sparql`, `bsbm/11.sparql` — all three project `bsbm:price`,
  a literal typed with the *custom* (non-XSD-builtin) datatype `bsbm:USD`
  (e.g. `"2703.12"^^bsbm:USD`). `run-sparql` prints these as an empty string (`""`,
  no value, no datatype) instead of the literal's lexical form + datatype IRI.
  Reproduced directly with a minimal query selecting one such triple, independent of
  `ORDER BY`/`OPTIONAL`/anything else in the three failing queries — looks like a real
  bug in how a custom (application-defined, non-XSD) datatype IRI is carried through
  `run-sparql`'s result printing, not an oracle-translation issue.

Three further queries `FAIL` (crash / non-zero exit, not `MISMATCH` — the frontend
rejects them before producing any rows to compare) on missing SPARQL features:
`bsbm/6.sparql` (`FILTER REGEX`), `bsbm/12.sparql` (`CONSTRUCT`). A golden fixture exists
for `6.sparql` (`0` rows — no product labels match `/camera/i` in this dataset) for whenever
`REGEX` support lands; `12` is skipped by `generate_sparql_golden.py`. (`bsbm/9.sparql`, a
`DESCRIBE`, now runs and matches: `0` rows, since `Review4711` is not in this dataset.)
