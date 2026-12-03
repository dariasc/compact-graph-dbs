#include <catch2/catch_test_macros.hpp>

#include <cgd/rdf/ntriples.hpp>

using cgd::rdf::ntriples::line_kind;
using cgd::rdf::ntriples::parse_line;

TEST_CASE("N-Triples parser reads RDF terms without changing their lexical form", "[rdf][ntriples]") {
    const auto parsed = parse_line(
        "<http://example/s> <http://example/p> \"a value with \\\"quotes\\\"\"@en-US . # trailing comment\r");

    REQUIRE(parsed.kind == line_kind::triple);
    REQUIRE(parsed.terms[0] == "<http://example/s>");
    REQUIRE(parsed.terms[1] == "<http://example/p>");
    REQUIRE(parsed.terms[2] == "\"a value with \\\"quotes\\\"\"@en-US");
}

TEST_CASE("N-Triples parser supports blank nodes and typed literals", "[rdf][ntriples]") {
    const auto blank = parse_line("_:subject <urn:predicate> _:object.");
    REQUIRE(blank.kind == line_kind::triple);
    REQUIRE(blank.terms[0] == "_:subject");
    REQUIRE(blank.terms[2] == "_:object");

    const auto typed = parse_line("<urn:s> <urn:p> \"42\"^^<http://www.w3.org/2001/XMLSchema#integer> .");
    REQUIRE(typed.kind == line_kind::triple);
    REQUIRE(typed.terms[2] == "\"42\"^^<http://www.w3.org/2001/XMLSchema#integer>");
}

TEST_CASE("N-Triples parser ignores blank and comment lines", "[rdf][ntriples]") {
    REQUIRE(parse_line("").kind == line_kind::blank);
    REQUIRE(parse_line("  \t # comment").kind == line_kind::blank);
}

TEST_CASE("N-Triples parser reports malformed input", "[rdf][ntriples]") {
    REQUIRE(parse_line("<urn:s> <urn:p> \"unterminated .").kind == line_kind::invalid);
    REQUIRE(parse_line("<urn:s> not-an-iri <urn:o> .").kind == line_kind::invalid);
    REQUIRE(parse_line("<urn:s> <urn:p> <urn:o>").kind == line_kind::invalid);
    REQUIRE(parse_line("<urn:s> <urn:p> <urn:o> . junk").kind == line_kind::invalid);
    REQUIRE(parse_line("<urn:s> <urn:p> \"bad\\qescape\" .").kind == line_kind::invalid);
    REQUIRE(parse_line("_:bad<label> <urn:p> <urn:o> .").kind == line_kind::invalid);
    REQUIRE(parse_line("<urn:s> <urn:p> \"bad scalar: \\U00110000\" .").kind == line_kind::invalid);
}
