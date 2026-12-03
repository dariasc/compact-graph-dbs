#include <catch2/catch_test_macros.hpp>

#include <stdexcept>
#include <string>
#include <type_traits>

#include <cgd/rpq/automaton.hpp>

static_assert(!std::is_copy_constructible<cgd::rpq::automaton>::value, "RPQ automata must have unique ownership");
static_assert(!std::is_copy_assignable<cgd::rpq::automaton>::value, "RPQ automata must have unique ownership");
static_assert(std::is_move_constructible<cgd::rpq::automaton>::value, "RPQ automata should transfer ownership");
static_assert(std::is_move_assignable<cgd::rpq::automaton>::value, "RPQ automata should transfer ownership");

TEST_CASE("malformed RPQ expressions are rejected", "[rpq][automaton][parse]") {
    for (const auto* expression : {"", "(<p>", "<p>garbage"}) {
        CAPTURE(expression);
        REQUIRE_THROWS_AS((cgd::rpq::automaton(expression, {{"<p>", 7}})), std::invalid_argument);
    }
}

TEST_CASE("RPQ automata reject unsupported state widths", "[rpq][automaton][states]") {
    std::string expression = "<p>";
    for (int i = 1; i < 16; ++i) {
        expression += "/<p>";
    }

    REQUIRE_THROWS_AS((cgd::rpq::automaton(expression, {{"<p>", 7}})), std::length_error);
}

TEST_CASE("RPQ automata accept the compatibility inverse spelling", "[rpq][automaton][inverse]") {
    cgd::rpq::automaton automaton("^<p>", {{"<p>", 7}});

    REQUIRE(automaton.valid());
    REQUIRE(automaton.labels().size() == 1);
    REQUIRE(automaton.labels().front().graph_predicate == 7);
    REQUIRE(automaton.labels().front().inverse);
}

TEST_CASE("RPQ predicate tokens containing regex syntax are mapped exactly", "[rpq][automaton][predicate]") {
    cgd::rpq::automaton automaton("<a.b>/<axb>", {{"<a.b>", 7}, {"<axb>", 11}});

    auto states = automaton.initial_states();
    states = automaton.next_forward_graph(states, 7, false);
    REQUIRE_FALSE(automaton.accepts_forward(states));
    states = automaton.next_forward_graph(states, 11, false);
    REQUIRE(automaton.accepts_forward(states));
}

TEST_CASE("directed predicate encoding does not collide with parser syntax", "[rpq][automaton][predicate]") {
    std::string expression;
    cgd::rpq::automaton::predicate_map_type predicates;
    for (uint64_t predicate = 1; predicate <= 45; ++predicate) {
        const auto token = "<p" + std::to_string(predicate) + ">";
        expression += (expression.empty() ? "" : "|") + token;
        predicates.emplace(token, predicate);
    }

    cgd::rpq::automaton automaton(expression, predicates);
    for (uint64_t predicate = 1; predicate <= 45; ++predicate) {
        CAPTURE(predicate);
        const auto states = automaton.next_forward_graph(automaton.initial_states(), predicate, false);
        REQUIRE(automaton.accepts_forward(states));
    }
}

TEST_CASE("directed predicates cannot exceed the nrgrep alphabet", "[rpq][automaton][predicate]") {
    std::string expression;
    cgd::rpq::automaton::predicate_map_type predicates;
    for (uint64_t predicate = 1; predicate <= 63; ++predicate) {
        const auto token = "<p" + std::to_string(predicate) + ">";
        expression += (expression.empty() ? "" : "|") + token;
        predicates.emplace(token, predicate);
    }

    cgd::rpq::automaton largest_supported(expression, predicates);
    REQUIRE(largest_supported.accepts_forward(
        largest_supported.next_forward_graph(largest_supported.initial_states(), 63, false)));

    expression += "|<p64>";
    predicates.emplace("<p64>", 64);
    REQUIRE_THROWS_AS(cgd::rpq::automaton(expression, predicates), std::length_error);
}
