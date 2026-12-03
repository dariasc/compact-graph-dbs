#include <catch2/catch_test_macros.hpp>

#include <sstream>
#include <string>
#include <vector>

#include "rpq_query_driver.hpp"

namespace {

const query_driver::id_map_type nodes{{"<s>", 1}, {"<o>", 2}};
const query_driver::id_map_type predicates{{"<p>", 7}, {"<q>", 11}};

} // namespace

TEST_CASE("legacy RPQ query driver preserves endpoint bindings", "[rpq][query-driver]") {
    struct test_case {
        const char* query;
        bool subject_bound;
        bool object_bound;
    };
    const std::vector<test_case> cases{
        {"?x <p> ?y\r", false, false},
        {"<s> <p> ?y\r", true, false},
        {"?x <p> <o>\r", false, true},
        {"<s> <p> <o>\r", true, true},
    };

    for (const auto& test : cases) {
        CAPTURE(test.query);
        const auto parsed = query_driver::parse_query_line(test.query, nodes, predicates);
        REQUIRE(parsed.flag_s == test.subject_bound);
        REQUIRE(parsed.flag_o == test.object_bound);
        if (test.subject_bound) {
            REQUIRE(parsed.s_id == 1);
        }
        if (test.object_bound) {
            REQUIRE(parsed.o_id == 2);
        }
        REQUIRE(parsed.query == "<p>");
    }
}

TEST_CASE("RPQ query driver preserves endpoint variable identities", "[rpq][query-driver][variables]") {
    const auto repeated = query_driver::parse_query_line("?source (<p>)* ?source\r", nodes, predicates);
    REQUIRE_FALSE(repeated.skip_flag);
    REQUIRE_FALSE(repeated.flag_s);
    REQUIRE_FALSE(repeated.flag_o);
    REQUIRE(repeated.s_variable_id == repeated.o_variable_id);

    const auto distinct = query_driver::parse_query_line("?source (<p>)* ?target\r", nodes, predicates);
    REQUIRE_FALSE(distinct.skip_flag);
    REQUIRE(distinct.s_variable_id != distinct.o_variable_id);
}

TEST_CASE("legacy RPQ query driver preserves path operators", "[rpq][query-driver]") {
    const auto parsed = query_driver::parse_query_line("?x (<p>|<q>)*/<%p> ?y\r", nodes, predicates);

    REQUIRE_FALSE(parsed.skip_flag);
    REQUIRE(parsed.query == "(<p>|<q>)*<%p>");
    REQUIRE(parsed.pred_map.size() == 2);
    REQUIRE(parsed.pred_map.at("<p>") == 7);
    REQUIRE(parsed.pred_map.at("<q>") == 11);
}

TEST_CASE("RPQ query streams accept line endings and reject malformed input", "[rpq][query-driver][parse]") {
    for (const auto* contents : {"?x <p> ?y\n", "?x <p> ?y\r\n"}) {
        std::istringstream input(contents);
        uint64_t query_number = 0;
        query_driver::parsed_rpq parsed;

        REQUIRE(query_driver::read_next_query(input, nodes, predicates, query_number, parsed));
        REQUIRE(query_number == 1);
        REQUIRE_FALSE(parsed.skip_flag);
        REQUIRE(parsed.query == "<p>");
    }

    std::istringstream malformed("\n?\n");
    uint64_t query_number = 0;
    query_driver::parsed_rpq parsed;
    for (uint64_t expected_number = 1; expected_number <= 2; ++expected_number) {
        REQUIRE(query_driver::read_next_query(malformed, nodes, predicates, query_number, parsed));
        REQUIRE(query_number == expected_number);
        REQUIRE(parsed.skip_flag);
    }
}

TEST_CASE("RPQ query driver supports numeric ID mode without dictionaries", "[rpq][query-driver][ids]") {
    const query_driver::id_map_type empty;
    const auto parsed = query_driver::parse_query_line("42 (<7>|<11>)*/<%7> 99\n", empty, empty, true);

    REQUIRE_FALSE(parsed.skip_flag);
    REQUIRE(parsed.flag_s);
    REQUIRE(parsed.flag_o);
    REQUIRE(parsed.s_id == 42);
    REQUIRE(parsed.o_id == 99);
    REQUIRE(parsed.query == "(<7>|<11>)*<%7>");
    REQUIRE(parsed.pred_map.size() == 2);
    REQUIRE(parsed.pred_map.at("<7>") == 7);
    REQUIRE(parsed.pred_map.at("<11>") == 11);

    REQUIRE(query_driver::parse_query_line("0 <7> ?y", empty, empty, true).skip_flag);
    REQUIRE(query_driver::parse_query_line("42 <0> ?y", empty, empty, true).skip_flag);
    REQUIRE(query_driver::parse_query_line("foo <7> ?y", empty, empty, true).skip_flag);
}

TEST_CASE("RPQ query driver maps absent predicates to sentinel ID 0 in dictionary mode", "[rpq][query-driver][parse]") {
    const auto parsed = query_driver::parse_query_line("?x (<p>|<absent>) ?y", nodes, predicates);
    REQUIRE_FALSE(parsed.skip_flag);
    REQUIRE(parsed.pred_map.at("<p>") == 7);
    REQUIRE(parsed.pred_map.at("<absent>") == 0);
}
