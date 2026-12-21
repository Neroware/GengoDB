#!/usr/bin/env python3
"""Offline tool: computes golden answer sets for the fuzzy `TRUTH ... OF` queries
(resources/sparql/coffee-fuzzy/ and coffee/misc/truth_crisp.sparql).

rdflib does not know the TRUTH extension. Each query is therefore translated by hand
into standard SPARQL over a *reified* graph, in which every triple is a resource with
its subject, predicate, object and truth degree, and the degree arithmetic is written
out. `<<s p o ?d>>` abbreviates such a reified triple pattern.

The degrees are listed in DEGREES (copied by hand from coffee.fttl), so the Fuzzy-Turtle
loader is checked as well.

Usage: python3 generate_fuzzy_golden.py   (needs `pip install rdflib`)
"""
import glob
import os
import re
import sys
from decimal import Decimal

try:
    import rdflib
    from rdflib.plugins.sparql.operators import register_custom_function
except ImportError:
    sys.exit("generate_fuzzy_golden.py needs rdflib: pip install rdflib")

sys.path.insert(0, os.path.dirname(__file__))
import rdflib_golden as golden

REPO = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", "..", ".."))
GOLDEN_DIR = os.path.join(os.path.dirname(__file__), "golden")
EX = rdflib.Namespace("http://example.org/")
R = rdflib.Namespace("urn:reified:")
ANNOTATION_RE = re.compile(r"\{[0-9.]+\}(?=\s*[.;,\]])")

# (subject, predicate, object) -> degree; None matches any blank node, literals are given by their lexical form
DEGREES = {
    ("bob", "drinks", "coffee"): "0.9", ("bob", "age", "30"): "0.95", ("bob", "nickname", "Bobby"): "0.6",
    ("coffee", "strong", "true"): "0.75", (None, "drinks", "coffee"): "0.6", ("bob", "drinks", "tea"): "0.4",
    ("bob", "drinks", "soda"): "0.2", ("bob", "drinks", "beer"): "0.5", ("daria", "drinks", "coffee"): "0.8",
    ("anna", "eats", "chocolate"): "1.0", ("bob", "eats", "steak"): "0.3", ("bob", "eats", "sushi"): "0.7",
    ("steve", "eats", "sushi"): "0.5", ("bob", "drinks", "miso"): "0.0", ("a", "rel", "b"): "0.9",
    ("b", "rel", "c"): "0.8", ("c", "rel", "a"): "0.5", ("a", "rel", "a"): "0.1", ("bob", "type", "Person"): "0.95",
    ("anna", "type", "Person"): "0.7", ("carla", "type", "Person"): "0.85", ("carla", "likes", "coffee"): "0.3",
    ("carla", "likes", "tea"): "0.9", ("carla", "note", "set {0.3} # not a degree"): "0.5",
    ("carla", "owns", None): "0.6", (None, "color", "red"): "0.4",
}

VERY = "SELECT ?p (?x * ?x AS ?t) { <<?p ex:drinks ex:coffee ?x>> }"
BGP = "SELECT ?person ?drink (?a * ?b AS ?t) { <<?person ex:drinks ?drink ?a>> <<?person ex:type ex:Person ?b>> }"
QUERIES = {
    "truth_single": "SELECT ?p ?t { <<?p ex:drinks ex:coffee ?t>> }",
    "truth_bgp": BGP,
    "truth_norm_product": BGP,
    "truth_syntax": "SELECT ?p ?o ?t { <<ex:carla ?p ?o ?t>> }",
    "truth_syntax_nested": "SELECT ?c (?x * ?y AS ?t) { <<ex:carla ex:owns ?b ?x>> <<?b ex:color ?c ?y>> }",
    "truth_threshold": "SELECT ?p ?d { <<?p ex:drinks ?d ?x>> FILTER(?x >= 0.5) }",
    "truth_optional": "SELECT ?p ?d (COALESCE(?x, 1.0) AS ?t) { <<?p ex:type ex:Person ?y>> OPTIONAL { <<?p ex:drinks ?d ?x>> } }",
    "truth_union": "SELECT ?p ?x ?t { { <<?p ex:eats ?x ?t>> } UNION { <<?p ex:drinks ?x ?t>> } }",
    "truth_nested": "SELECT ?p ?d ?x (?x * ?y AS ?t) { <<?p ex:type ex:Person ?y>> <<?p ex:drinks ?d ?x>> }",
    "truth_hedge_very": VERY,
    "truth_hedge_iri": VERY,
    "truth_hedge_prefixed": VERY,
    "truth_hedge_extremely": "SELECT ?p (?x * ?x * ?x AS ?t) { <<?p ex:drinks ex:coffee ?x>> }",
    "truth_hedge_more_or_less": "SELECT ?p (r:sqrt(?x) AS ?t) { <<?p ex:drinks ex:coffee ?x>> }",
    "truth_hedge_not": "SELECT ?p (1.0 - ?x AS ?t) { <<?p ex:drinks ex:coffee ?x>> }",
    "truth_hedge_bgp": "SELECT ?p ?d (?x * ?y * ?x * ?y AS ?t) { <<?p ex:drinks ?d ?x>> <<?p ex:type ex:Person ?y>> }",
    "truth_hedge_nested": """SELECT ?p ?d ?i (?i * ?y * ?i * ?y AS ?t) {
        <<?p ex:type ex:Person ?y>> <<?p ex:drinks ?d ?x>> BIND(1.0 - ?x AS ?i) }""",
    "truth_hedge_only_toplevel": "SELECT ?p { <<?p ex:drinks ex:coffee ?x>> }",
    "truth_hedge_optional": "SELECT ?p ?d (1.0 - COALESCE(?x, 1.0) AS ?t) { <<?p ex:type ex:Person ?y>> OPTIONAL { <<?p ex:drinks ?d ?x>> } }",
    # '>' instead of '>=': 0.9f * 0.9f is below 0.81f, see the query file
    "truth_hedge_threshold_boundary": "SELECT ?p ?d { <<?p ex:drinks ?d ?x>> FILTER(?x * ?x > 0.81) }",
    "truth_hedge_threshold_not": "SELECT ?p ?d { <<?p ex:drinks ?d ?x>> <<?p ex:type ex:Person ?y>> FILTER(1.0 - ?x * ?y >= 0.5) }",
    "truth_hedge_threshold_very": "SELECT ?p ?d { <<?p ex:drinks ?d ?x>> FILTER(?x * ?x >= 0.36) }",
    "truth_nested_hedge_only": "SELECT ?p ?d (?y * ?x * ?x AS ?t) { <<?p ex:type ex:Person ?y>> <<?p ex:drinks ?d ?x>> }",
    "truth_nested_hedge_optional": """SELECT ?p ?d (?y * COALESCE(?x * ?x, 1.0) AS ?t) {
        <<?p ex:type ex:Person ?y>> OPTIONAL { <<?p ex:drinks ?d ?x>> } }""",
    "truth_nested_not_optional": """SELECT ?p ?d (?y * COALESCE(1.0 - ?x, 1.0) AS ?t) {
        <<?p ex:type ex:Person ?y>> OPTIONAL { <<?p ex:drinks ?d ?x>> } }""",
    "truth_nested_threshold_child": "SELECT ?p ?d (?x * ?y AS ?t) { <<?p ex:type ex:Person ?y>> <<?p ex:drinks ?d ?x>> FILTER(?x >= 0.4) }",
    "truth_threshold_nested_not": "SELECT ?p ?d { <<?p ex:type ex:Person ?y>> <<?p ex:drinks ?d ?x>> FILTER(?y * (1.0 - ?x) >= 0.5) }",
    "truth_threshold_optional": """SELECT ?p ?c ?d { <<?p ex:type ex:Person ?y>>
        OPTIONAL { <<?p ex:cup ?c ?x>> <<?c ex:drinks ?d ?z>> } FILTER(?y * COALESCE(?x * ?z, 1.0) >= 0.65) }""",
    "truth_threshold_optional_only": """SELECT ?p ?d { <<?p ex:type ex:Person ?y>>
        OPTIONAL { <<?p ex:drinks ?d ?x>> } FILTER(COALESCE(?x, 1.0) >= 0.5) }""",
    "truth_union_multi_triple": """SELECT ?p ?x ?t {
        { <<?p ex:drinks ?x ?a>> <<?p ex:type ex:Person ?b>> BIND(?a * ?b AS ?t) } UNION { <<?p ex:eats ?x ?t>> } }""",
    "truth_union_nested": """SELECT ?p ?x (?y * ?z AS ?t) { <<?p ex:type ex:Person ?y>>
        { <<?p ex:eats ?x ?z>> } UNION { <<?p ex:drinks ?x ?a>> BIND(1.0 - ?a AS ?z) } UNION { <<?p ex:likes ?x ?z>> } }""",
    "truth_in_optional_filter": "SELECT ?p ?d ?t { <<?p ex:type ex:Person ?y>> OPTIONAL { <<?p ex:drinks ?d ?t>> FILTER(?t > 0.45) } }",
    "truth_preceding_triple": "SELECT ?p ?d ?t { <<?p ex:type ex:Person ?y>> <<?p ex:drinks ?d ?t>> }",
    "truth_optional_nested": """SELECT ?p ?c ?d ?s (?y * COALESCE(?e, 1.0) * COALESCE(?f * ?g, 1.0) AS ?t) {
        <<?p ex:type ex:Person ?y>>
        OPTIONAL { <<?p ex:cup ?c ?e>> OPTIONAL { <<?c ex:drinks ?d ?f>> <<?d ex:strong ?s ?g>> } } }""",
    "truth_no_triples": "SELECT ?p (1 AS ?x) (1.0 AS ?t) { <<?p ex:type ex:Person ?y>> }",
}


def local_key(term):
    if isinstance(term, rdflib.BNode):
        return None
    return str(term).removeprefix(str(EX))


def load_reified(path, degrees):
    with open(os.path.join(REPO, path)) as f:
        text, annotations = ANNOTATION_RE.subn("", f.read())
    if annotations != len(degrees):
        sys.exit(f"{path} has {annotations} truth degrees, but {len(degrees)} are listed")
    crisp = rdflib.Graph().parse(data=text, format="turtle")
    reified, used = rdflib.Graph(), set()
    for s, p, o in crisp:
        key = (local_key(s), local_key(p), local_key(o))
        used.add(key)
        node = rdflib.BNode()
        reified.add((node, R.s, s))
        reified.add((node, R.p, p))
        reified.add((node, R.o, o))
        reified.add((node, R.d, rdflib.Literal(Decimal(degrees.get(key, "1.0")))))
    if missing := set(degrees) - used:
        sys.exit(f"{path} lacks the triples {missing}")
    return reified


def evaluate(graph, query):
    query = re.sub(r"<<(\S+) (\S+) (\S+) (\S+)>>", r"[] r:s \1 ; r:p \2 ; r:o \3 ; r:d \4 .", query)
    result = graph.query(f"PREFIX ex: <{EX}>\nPREFIX r: <{R}>\n{query}")
    return [tuple(golden.term_key(term) for term in row) for row in result]


def main():
    register_custom_function(R.sqrt, lambda x: rdflib.Literal(x.toPython().sqrt()))
    fuzzy = load_reified("resources/ttl/coffee-fuzzy/coffee.fttl", DEGREES)
    files = {os.path.basename(path)[:-len(".sparql")] for path in glob.glob(os.path.join(REPO, "resources/sparql/coffee-fuzzy/*.sparql"))}
    if files != set(QUERIES):
        sys.exit(f"queries and translations differ: {sorted(files ^ set(QUERIES))}")
    for name, query in QUERIES.items():
        n = golden.write_golden(os.path.join(GOLDEN_DIR, f"coffee-fuzzy__{name}.sparql.json"), evaluate(fuzzy, query))
        print(f"wrote {name} ({n} rows)")
    crisp = load_reified("resources/ttl/coffee/coffee.ttl", {})
    n = golden.write_golden(os.path.join(GOLDEN_DIR, "coffee__misc__truth_crisp.sparql.json"), evaluate(crisp, QUERIES["truth_single"]))
    print(f"wrote truth_crisp ({n} rows)")


if __name__ == "__main__":
    main()
