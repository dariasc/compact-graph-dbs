#include <catch2/catch_test_macros.hpp>

#include <sstream>
#include <string>
#include <variant>

#include <cgd/crpq/compiled_query.hpp>

#include "crpq_query_driver.hpp"

namespace {

const crpq_query_driver::id_map_type nodes{{"<http://example.org/s>", 1}, {"<http://example.org/o>", 2}};
const crpq_query_driver::id_map_type predicates{{"<http://example.org/p>", 7}, {"<http://example.org/q>", 11}};

} // namespace

TEST_CASE("CRPQ query driver parses conjunctive triple and path patterns", "[crpq][query-driver]") {
    const auto parsed = crpq_query_driver::parse_query_line(
        "<http://example.org/s> <http://example.org/p> ?x . "
        "?x (<http://example.org/p>/<http://example.org/q>)* <http://example.org/o> . "
        "?x ?predicate <http://example.org/o> .",
        nodes, predicates);

    REQUIRE_FALSE(parsed.skip_flag);
    REQUIRE(parsed.query.size() == 3);
    REQUIRE(parsed.predicates.size() == 2);

    const auto& first = std::get<cgd::crpq::path_pattern>(parsed.query[0]);
    const auto& second = std::get<cgd::crpq::path_pattern>(parsed.query[1]);
    const auto& third = std::get<cgd::ltj::triple_pattern>(parsed.query[2]);
    REQUIRE_FALSE(first.term_s.is_variable);
    REQUIRE(first.term_o.is_variable);
    REQUIRE(second.term_s.value == first.term_o.value);
    REQUIRE_FALSE(second.term_o.is_variable);
    REQUIRE(third.term_s.value == first.term_o.value);
    REQUIRE(third.term_p.is_variable);
}

TEST_CASE("CRPQ query driver pushes inverse paths through groups", "[crpq][query-driver][inverse]") {
    const auto parsed = crpq_query_driver::parse_query_line(
        "?x ^((<http://example.org/p>|<http://example.org/q>))+ ?y .", nodes, predicates);

    REQUIRE_FALSE(parsed.skip_flag);
    cgd::crpq::compiled_query plan(parsed.query, parsed.predicates);
    const auto& path = std::get<cgd::crpq::compiled_path_pattern>(plan.patterns().front());
    REQUIRE(path.automaton.labels().size() == 2);
    REQUIRE(path.automaton.labels()[0].inverse);
    REQUIRE(path.automaton.labels()[1].inverse);
}

TEST_CASE("CRPQ query driver keeps variable identities across atoms", "[crpq][query-driver][variables]") {
    const auto parsed = crpq_query_driver::parse_query_line(
        "?x <http://example.org/p> ?y . ?y <http://example.org/q> ?x .", nodes, predicates);

    REQUIRE_FALSE(parsed.skip_flag);
    const auto& first = std::get<cgd::crpq::path_pattern>(parsed.query[0]);
    const auto& second = std::get<cgd::crpq::path_pattern>(parsed.query[1]);
    REQUIRE(first.term_s.value == second.term_o.value);
    REQUIRE(first.term_o.value == second.term_s.value);
}

TEST_CASE("CRPQ query streams number and reject malformed queries", "[crpq][query-driver][parse]") {
    std::istringstream input("?x <http://example.org/p> ?y .\n1,?x <http://example.org/p> ?y .\n");
    uint64_t query_number = 0;
    crpq_query_driver::parsed_crpq parsed;

    REQUIRE(crpq_query_driver::read_next_query(input, nodes, predicates, query_number, parsed));
    REQUIRE(query_number == 1);
    REQUIRE_FALSE(parsed.skip_flag);
    REQUIRE(crpq_query_driver::read_next_query(input, nodes, predicates, query_number, parsed));
    REQUIRE(query_number == 2);
    REQUIRE(parsed.skip_flag);
}

TEST_CASE("CRPQ query driver supports numeric ID mode without dictionaries", "[crpq][query-driver][ids]") {
    const crpq_query_driver::id_map_type empty;
    const auto parsed = crpq_query_driver::parse_query_line(
        "42 7 ?x . ?x (<7>|^<11>)+ 99 . ?x ?p 99 .", empty, empty, true);

    REQUIRE_FALSE(parsed.skip_flag);
    REQUIRE(parsed.query.size() == 3);
    REQUIRE(parsed.predicates.size() == 2);
    REQUIRE(parsed.predicates.at("<7>") == 7);
    REQUIRE(parsed.predicates.at("<11>") == 11);

    const auto& first = std::get<cgd::ltj::triple_pattern>(parsed.query[0]);
    REQUIRE_FALSE(first.term_s.is_variable);
    REQUIRE(first.term_s.value == 42);
    REQUIRE_FALSE(first.term_p.is_variable);
    REQUIRE(first.term_p.value == 7);
    REQUIRE(first.term_o.is_variable);

    const auto& second = std::get<cgd::crpq::path_pattern>(parsed.query[1]);
    REQUIRE(second.term_s.is_variable);
    REQUIRE(second.term_s.value == first.term_o.value);
    REQUIRE_FALSE(second.term_o.is_variable);
    REQUIRE(second.term_o.value == 99);

    // Reject zero or non-numeric IDs in numeric mode
    REQUIRE(crpq_query_driver::parse_query_line("0 <7> ?x .", empty, empty, true).skip_flag);
    REQUIRE(crpq_query_driver::parse_query_line("42 <0> ?x .", empty, empty, true).skip_flag);
    REQUIRE(crpq_query_driver::parse_query_line("foo <7> ?x .", empty, empty, true).skip_flag);
}
