#include <catch2/catch_test_macros.hpp>

#include "test_support.hpp"

namespace {

using test_support::binding_type;
using test_support::normalize;
using test_support::result_type;

void require_query(const std::string& query, result_type expected) {
    expected = normalize(std::move(expected));
    const auto variants = test_support::run_all_variants(query);
    for (const auto& variant : variants) {
        INFO("variant: " << variant.name);
        INFO("query: " << query);
        REQUIRE(variant.result == expected);
    }
}

template <class Index, class Iterator> void require_iterator_contract() {
    auto data = test_support::motif_graph();
    Index index(data);
    auto pattern = test_support::all_variable_pattern();
    Iterator iterator(&pattern, &index);

    REQUIRE_FALSE(iterator.is_empty());
    REQUIRE(iterator.nfixed == 0);
    REQUIRE(iterator.leap(0) == 1);
    REQUIRE(iterator.exists(rdf::s, 1));
    REQUIRE_FALSE(iterator.exists(rdf::s, 4));

    iterator.leap_done();
    REQUIRE(iterator.leap(0) == 1);
    iterator.down(0, 1);
    REQUIRE(iterator.nfixed == 1);

    REQUIRE(iterator.leap(1) == 1);
    iterator.down(1, 1);
    REQUIRE(iterator.nfixed == 2);
    REQUIRE(iterator.seek_all(2) == std::vector<uint64_t>{1, 2});

    iterator.up(1);
    iterator.up(0);
    REQUIRE(iterator.nfixed == 0);
    iterator.leap_done();
    REQUIRE(iterator.leap(0, 2) == 2);
}

} // namespace

TEST_CASE("query answers agree across index and VEO variants", "[query]") {
    SECTION("all-variable scan") {
        result_type expected;
        for (const auto& triple : test_support::motif_graph()) {
            expected.push_back(binding_type{{0, triple[0]}, {1, triple[1]}, {2, triple[2]}});
        }
        require_query("?s ?p ?o", expected);
    }

    SECTION("subject and object variables") {
        require_query("?s 1 ?o", {{{0, 1}, {1, 1}},
                                    {{0, 1}, {1, 2}},
                                    {{0, 2}, {1, 3}},
                                    {{0, 3}, {1, 1}}});
    }

    SECTION("predicate variable") {
        require_query("?s ?p 4", {{{0, 1}, {1, 2}}, {{0, 2}, {1, 2}}});
    }

    SECTION("chain join") {
        require_query("?x 1 ?y . ?y 1 ?z", {{{0, 1}, {1, 1}, {2, 1}},
                                              {{0, 1}, {1, 1}, {2, 2}},
                                              {{0, 1}, {1, 2}, {2, 3}},
                                              {{0, 2}, {1, 3}, {2, 1}},
                                              {{0, 3}, {1, 1}, {2, 1}},
                                              {{0, 3}, {1, 1}, {2, 2}}});
    }

    SECTION("star join") {
        require_query("?x 2 ?food . ?x 3 6", {{{0, 1}, {1, 4}},
                                                {{0, 2}, {1, 4}},
                                                {{0, 3}, {1, 5}}});
    }

    SECTION("cycle join") {
        require_query("?x 1 ?y . ?y 1 ?z . ?z 1 ?x", {{{0, 1}, {1, 1}, {2, 1}},
                                                        {{0, 1}, {1, 2}, {2, 3}},
                                                        {{0, 2}, {1, 3}, {2, 1}},
                                                        {{0, 3}, {1, 1}, {2, 2}}});
    }

    SECTION("missing constant") {
        require_query("?s 9 ?o", {});
    }
}

TEST_CASE("repeated variables within one triple pattern are rejected", "[query][repeated-variable]") {
    for (const std::string& query : {"?x 1 ?x", "?x ?x ?o", "?s ?x ?x", "?x ?x ?x"}) {
        INFO("query: " << query);
        REQUIRE_THROWS_AS(test_support::run_all_variants(query), std::invalid_argument);
    }
}

TEST_CASE("static and dynamic compact tries expose the same navigation", "[trie]") {
    auto data = test_support::motif_graph();
    std::sort(data.begin(), data.end(), cltj::comparator_order(0));

    std::vector<uint32_t> symbols;
    std::vector<uint64_t> lengths;
    cltj::helper::sym_level(data, cltj::spo_orders[0], 0, 3, symbols, lengths);

    cltj::compact_trie static_trie(symbols, lengths);
    cltj::compact_trie_dyn<> dynamic_trie(symbols, lengths);

    REQUIRE(static_trie.seq.size() == symbols.size());
    REQUIRE(dynamic_trie.seq.size() == symbols.size() + 1);

    for (uint64_t node = 0; node < symbols.size(); ++node) {
        INFO("node: " << node);
        REQUIRE(static_trie.children(node) == dynamic_trie.children(node));
        REQUIRE(static_trie.first_child(node) == dynamic_trie.first_child(node));
        REQUIRE(test_support::children_values(static_trie, node) ==
                test_support::children_values(dynamic_trie, node));
    }

    const auto root_children = static_trie.children(0);
    REQUIRE(root_children > 1);
    for (uint64_t child = 1; child <= root_children; ++child) {
        REQUIRE(static_trie.child(0, child) == dynamic_trie.child(0, child));
    }
    REQUIRE(static_trie.nodeselect(0) == dynamic_trie.nodeselect(0));

    const auto first = static_trie.first_child(0);
    const auto last = first + root_children - 1;
    for (const uint32_t value : {1U, 2U, 4U, 7U, 9U}) {
        INFO("seek value: " << value);
        REQUIRE(static_trie.binary_search_seek(value, first, last) ==
                dynamic_trie.binary_search_seek(value, first, last));
    }
}

TEST_CASE("LTJ iterators preserve traversal behavior", "[iterator]") {
    SECTION("static full trie") {
        require_iterator_contract<cltj::compact_ltj,
                                  ltj::ltj_iterator_lite<cltj::compact_ltj, uint8_t, uint64_t>>();
    }
    SECTION("dynamic full trie") {
        require_iterator_contract<cltj::compact_dyn_ltj,
                                  ltj::ltj_iterator_dyn<cltj::compact_dyn_ltj, uint8_t, uint64_t>>();
    }
    SECTION("static meta-trie") {
        require_iterator_contract<cltj::compact_ltj_metatrie,
                                  ltj::ltj_iterator_metatrie<cltj::compact_ltj_metatrie, uint8_t, uint64_t>>();
    }
    SECTION("dynamic meta-trie") {
        require_iterator_contract<
            cltj::compact_ltj_metatrie_dyn,
            ltj::ltj_iterator_metatrie_dyn<cltj::compact_ltj_metatrie_dyn, uint8_t, uint64_t>>();
    }
}
