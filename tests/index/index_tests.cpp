#include <catch2/catch_test_macros.hpp>

#include <numeric>

#include "test_support.hpp"

// Behavioral checks shared by the CLTJ and Ring index implementations.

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
    REQUIRE(iterator.exists(cgd::rdf::s, 1));
    REQUIRE_FALSE(iterator.exists(cgd::rdf::s, 4));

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

template <class Index, class Iterator> void require_fixed_one_subtree_sizes() {
    auto data = test_support::motif_graph();
    Index index(data);

    for (uint8_t fixed = cgd::rdf::s; fixed <= cgd::rdf::o; ++fixed) {
        uint32_t maximum = 0;
        for (const auto& triple : data) {
            maximum = std::max(maximum, triple[fixed]);
        }
        for (uint32_t value = 1; value <= maximum; ++value) {
            const auto expected = static_cast<uint64_t>(
                std::count_if(data.begin(), data.end(), [&](const auto& triple) { return triple[fixed] == value; }));
            if (expected == 0) {
                continue;
            }

            cgd::ltj::triple_pattern pattern;
            pattern.var_s(0);
            pattern.var_p(1);
            pattern.var_o(2);
            if (fixed == cgd::rdf::s) {
                pattern.const_s(value);
            } else if (fixed == cgd::rdf::p) {
                pattern.const_p(value);
            } else {
                pattern.const_o(value);
            }
            Iterator iterator(&pattern, &index);
            REQUIRE_FALSE(iterator.is_empty());
            REQUIRE(iterator.nfixed == 1);

            for (uint8_t remaining = cgd::rdf::s; remaining <= cgd::rdf::o; ++remaining) {
                if (remaining == fixed) {
                    continue;
                }
                CAPTURE(fixed, value, remaining);
                REQUIRE(iterator.subtree_size_fixed1(static_cast<cgd::rdf::state_type>(remaining)) == expected);
            }
        }
    }
}

template <class Index, class Iterator>
void require_cltj_boundary_results(const std::vector<cgd::rdf::triple>& data, const std::string& query,
                                   const result_type& expected) {
    using adaptive_veo = cgd::ltj::veo::adaptive<Iterator, cgd::ltj::util::trait_size>;
    using global_veo = cgd::ltj::veo::simple<Iterator, cgd::ltj::util::trait_size>;
    INFO("index: " << typeid(Index).name());
    {
        INFO("VEO: adaptive");
        REQUIRE(test_support::run_query_on_data<Index, Iterator, adaptive_veo>(data, query) == expected);
    }
    {
        INFO("VEO: global");
        REQUIRE(test_support::run_query_on_data<Index, Iterator, global_veo>(data, query) == expected);
    }
}

void require_matching_intersection_estimate(const std::string& query, cgd::rdf::state_type component) {
    auto ring_data = test_support::motif_graph();
    auto uring_data = ring_data;
    auto compact_ring_data = ring_data;
    auto select_ring_data = ring_data;
    auto compact_uring_data = ring_data;
    cgd::ring::index<> ring_index(ring_data);
    cgd::ring::unidirectional_index<> uring_index(uring_data);
    cgd::ring::compressed_index compact_ring_index(compact_ring_data);
    cgd::ring::plain_index select_ring_index(select_ring_data);
    cgd::ring::compressed_unidirectional_index compact_uring_index(compact_uring_data);
    auto pattern = cgd::rdf::ids::get_query(query).at(0);

    using ring_iterator = cgd::ring::iterator<cgd::ring::index<>, uint8_t, uint64_t>;
    using uring_iterator = cgd::ring::unidirectional_iterator<cgd::ring::unidirectional_index<>, uint8_t, uint64_t>;
    using compact_ring_iterator = cgd::ring::iterator<cgd::ring::compressed_index, uint8_t, uint64_t>;
    using select_ring_iterator = cgd::ring::iterator<cgd::ring::plain_index, uint8_t, uint64_t>;
    using compact_uring_iterator = cgd::ring::unidirectional_iterator<cgd::ring::compressed_unidirectional_index, uint8_t, uint64_t>;
    ring_iterator ring_iter(&pattern, &ring_index);
    uring_iterator uring_iter(&pattern, &uring_index);
    compact_ring_iterator compact_ring_iter(&pattern, &compact_ring_index);
    select_ring_iterator select_ring_iter(&pattern, &select_ring_index);
    compact_uring_iterator compact_uring_iter(&pattern, &compact_uring_index);

    REQUIRE_FALSE(ring_iter.is_empty());
    REQUIRE_FALSE(uring_iter.is_empty());
    REQUIRE_FALSE(compact_ring_iter.is_empty());
    REQUIRE_FALSE(select_ring_iter.is_empty());
    REQUIRE_FALSE(compact_uring_iter.is_empty());

    const auto ring_weights =
        cgd::ring::util::trait_intersect<test_support::ring_intersection_depth>::get(&ring_index, ring_iter, component);
    const auto uring_weights = cgd::ring::util::trait_intersect_unidirectional<test_support::ring_intersection_depth>::get(
        &uring_index, uring_iter, component);
    const auto compact_ring_weights = cgd::ring::util::trait_intersect<test_support::ring_intersection_depth>::get(
        &compact_ring_index, compact_ring_iter, component);
    const auto select_ring_weights = cgd::ring::util::trait_intersect<test_support::ring_intersection_depth>::get(
        &select_ring_index, select_ring_iter, component);
    const auto compact_uring_weights =
        cgd::ring::util::trait_intersect_unidirectional<test_support::ring_intersection_depth>::get(
            &compact_uring_index, compact_uring_iter, component);

    REQUIRE(ring_weights.size() == (1ULL << test_support::ring_intersection_depth));
    REQUIRE(uring_weights == ring_weights);
    REQUIRE(compact_ring_weights == ring_weights);
    REQUIRE(select_ring_weights == ring_weights);
    REQUIRE(compact_uring_weights == ring_weights);
    REQUIRE(std::accumulate(ring_weights.begin(), ring_weights.end(), uint64_t{0}) == ring_iter.interval_length());
    REQUIRE(std::accumulate(uring_weights.begin(), uring_weights.end(), uint64_t{0}) == uring_iter.interval_length());
    REQUIRE(std::accumulate(compact_ring_weights.begin(), compact_ring_weights.end(), uint64_t{0}) ==
            compact_ring_iter.interval_length());
    REQUIRE(std::accumulate(select_ring_weights.begin(), select_ring_weights.end(), uint64_t{0}) ==
            select_ring_iter.interval_length());
    REQUIRE(std::accumulate(compact_uring_weights.begin(), compact_uring_weights.end(), uint64_t{0}) ==
            compact_uring_iter.interval_length());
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
        require_query("?s 1 ?o", {{{0, 1}, {1, 1}}, {{0, 1}, {1, 2}}, {{0, 2}, {1, 3}}, {{0, 3}, {1, 1}}});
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
        require_query("?x 2 ?food . ?x 3 6", {{{0, 1}, {1, 4}}, {{0, 2}, {1, 4}}, {{0, 3}, {1, 5}}});
    }

    SECTION("cycle join") {
        require_query(
            "?x 1 ?y . ?y 1 ?z . ?z 1 ?x",
            {{{0, 1}, {1, 1}, {2, 1}}, {{0, 1}, {1, 2}, {2, 3}}, {{0, 2}, {1, 3}, {2, 1}}, {{0, 3}, {1, 1}, {2, 2}}});
    }

    SECTION("missing constant") {
        require_query("?s 9 ?o", {});
    }

    SECTION("subject constant") {
        require_query("1 ?p ?o", {{{0, 1}, {1, 1}}, {{0, 1}, {1, 2}}, {{0, 2}, {1, 4}}, {{0, 3}, {1, 6}}});
    }

    SECTION("subject and predicate constants") {
        require_query("1 1 ?o", {{{0, 1}}, {{0, 2}}});
    }

    SECTION("predicate and object constants") {
        require_query("?s 2 4", {{{0, 1}}, {{0, 2}}});
    }

    SECTION("subject and object constants") {
        require_query("1 ?p 4", {{{0, 2}}});
    }

    SECTION("matching fully bound pattern") {
        require_query("1 1 2", result_type{binding_type{}});
    }

    SECTION("nonmatching fully bound pattern") {
        require_query("1 1 9", {});
    }

    SECTION("missing subject") {
        require_query("9 ?p ?o", {});
    }

    SECTION("missing object") {
        require_query("?s ?p 9", {});
    }
}

TEST_CASE("Ring intersection estimates preserve interval cardinality", "[ring][intersection]") {
    SECTION("open intervals") {
        require_matching_intersection_estimate("?s ?p ?o", cgd::rdf::s);
        require_matching_intersection_estimate("?s ?p ?o", cgd::rdf::p);
        require_matching_intersection_estimate("?s ?p ?o", cgd::rdf::o);
    }

    SECTION("forward subject estimate") {
        require_matching_intersection_estimate("?s ?p 1", cgd::rdf::s);
    }

    SECTION("forward predicate estimate") {
        require_matching_intersection_estimate("1 ?p ?o", cgd::rdf::p);
    }

    SECTION("forward object estimate") {
        require_matching_intersection_estimate("?s 1 ?o", cgd::rdf::o);
    }

    SECTION("two fixed components") {
        require_matching_intersection_estimate("1 1 ?o", cgd::rdf::o);
        require_matching_intersection_estimate("?s 2 4", cgd::rdf::s);
        require_matching_intersection_estimate("1 ?p 4", cgd::rdf::p);
    }
}

TEST_CASE("CLTJ and Ring indices handle boundary datasets", "[construction]") {
    using ring_iterator = cgd::ring::iterator<cgd::ring::index<>, uint8_t, uint64_t>;
    using ring_veo = cgd::ltj::veo::adaptive<ring_iterator, cgd::ring::util::trait_size>;
    using iring_veo =
        cgd::ring::veo::adaptive_intersection<ring_iterator,
                                             cgd::ring::util::trait_intersect<test_support::ring_intersection_depth>>;
    using uring_iterator = cgd::ring::unidirectional_iterator<cgd::ring::unidirectional_index<>, uint8_t, uint64_t>;
    using uring_veo = cgd::ltj::veo::adaptive<uring_iterator, cgd::ring::util::trait_size>;
    using iuring_veo = cgd::ring::veo::adaptive_intersection<
        uring_iterator, cgd::ring::util::trait_intersect_unidirectional<test_support::ring_intersection_depth>>;

    auto require_results = [&](const std::vector<cgd::rdf::triple>& data, const std::string& query,
                               result_type expected) {
        expected = normalize(std::move(expected));

        using static_full_iterator = cgd::cltj::iterator<cgd::cltj::index, uint8_t, uint64_t>;
        using static_meta_iterator = cgd::cltj::metatrie_iterator<cgd::cltj::metatrie_index, uint8_t, uint64_t>;
        using dynamic_full_iterator = cgd::cltj::dynamic_iterator<cgd::cltj::dynamic_index, uint8_t, uint64_t>;
        using dynamic_meta_iterator = cgd::cltj::dynamic_metatrie_iterator<cgd::cltj::dynamic_metatrie_index, uint8_t, uint64_t>;
        require_cltj_boundary_results<cgd::cltj::index, static_full_iterator>(data, query, expected);
        require_cltj_boundary_results<cgd::cltj::metatrie_index, static_meta_iterator>(data, query, expected);
        require_cltj_boundary_results<cgd::cltj::dynamic_index, dynamic_full_iterator>(data, query, expected);
        require_cltj_boundary_results<cgd::cltj::dynamic_metatrie_index, dynamic_meta_iterator>(data, query, expected);

        REQUIRE(test_support::run_query_on_data<cgd::ring::index<>, ring_iterator, ring_veo>(data, query) == expected);
        REQUIRE(test_support::run_query_on_data<cgd::ring::index<>, ring_iterator, iring_veo>(data, query) == expected);
        REQUIRE(test_support::run_query_on_data<cgd::ring::unidirectional_index<>, uring_iterator, uring_veo>(data, query) == expected);
        REQUIRE(test_support::run_query_on_data<cgd::ring::unidirectional_index<>, uring_iterator, iuring_veo>(data, query) == expected);
        using byte_iterator = cgd::ring::iterator<cgd::ring::byte_index, uint8_t, uint64_t>;
        using byte_veo = cgd::ltj::veo::adaptive<byte_iterator, cgd::ring::util::trait_size>;
        using byte_iring_veo =
            cgd::ring::veo::adaptive_intersection<byte_iterator,
                                                 cgd::ring::util::trait_intersect<test_support::ring_intersection_depth>>;
        REQUIRE(test_support::run_query_on_data<cgd::ring::byte_index, byte_iterator, byte_veo>(data, query) == expected);
        REQUIRE(test_support::run_query_on_data<cgd::ring::byte_index, byte_iterator, byte_iring_veo>(data, query) == expected);

        using hybrid_iterator = cgd::ring::iterator<cgd::ring::hybrid_index, uint8_t, uint64_t>;
        using hybrid_veo = cgd::ltj::veo::adaptive<hybrid_iterator, cgd::ring::util::trait_size>;
        using hybrid_iring_veo =
            cgd::ring::veo::adaptive_intersection<hybrid_iterator,
                                                 cgd::ring::util::trait_intersect<test_support::ring_intersection_depth>>;
        REQUIRE(test_support::run_query_on_data<cgd::ring::hybrid_index, hybrid_iterator, hybrid_veo>(data, query) == expected);
        REQUIRE(test_support::run_query_on_data<cgd::ring::hybrid_index, hybrid_iterator, hybrid_iring_veo>(data, query) == expected);

        using byte_uring_iterator = cgd::ring::unidirectional_iterator<cgd::ring::byte_unidirectional_index, uint8_t, uint64_t>;
        using byte_uring_veo = cgd::ltj::veo::adaptive<byte_uring_iterator, cgd::ring::util::trait_size>;
        using byte_iuring_veo = cgd::ring::veo::adaptive_intersection<
            byte_uring_iterator, cgd::ring::util::trait_intersect_unidirectional<test_support::ring_intersection_depth>>;
        REQUIRE(test_support::run_query_on_data<cgd::ring::byte_unidirectional_index, byte_uring_iterator, byte_uring_veo>(data, query) == expected);
        REQUIRE(test_support::run_query_on_data<cgd::ring::byte_unidirectional_index, byte_uring_iterator, byte_iuring_veo>(data, query) == expected);

        using hybrid_uring_iterator = cgd::ring::unidirectional_iterator<cgd::ring::hybrid_unidirectional_index, uint8_t, uint64_t>;
        using hybrid_uring_veo = cgd::ltj::veo::adaptive<hybrid_uring_iterator, cgd::ring::util::trait_size>;
        using hybrid_iuring_veo = cgd::ring::veo::adaptive_intersection<
            hybrid_uring_iterator, cgd::ring::util::trait_intersect_unidirectional<test_support::ring_intersection_depth>>;
        REQUIRE(test_support::run_query_on_data<cgd::ring::hybrid_unidirectional_index, hybrid_uring_iterator, hybrid_uring_veo>(data, query) == expected);
        REQUIRE(test_support::run_query_on_data<cgd::ring::hybrid_unidirectional_index, hybrid_uring_iterator, hybrid_iuring_veo>(data, query) == expected);
    };

    SECTION("empty graph") {
        require_results({}, "?s ?p ?o", {});
    }

    SECTION("single triple") {
        require_results({{1, 1, 1}}, "?s ?p ?o", {{{0, 1}, {1, 1}, {2, 1}}});
    }

    SECTION("duplicate triples") {
        require_results({{1, 1, 1}, {1, 1, 1}}, "?s ?p ?o", {{{0, 1}, {1, 1}, {2, 1}}});
    }

    SECTION("sparse subject and object identifiers") {
        require_results({{2, 1, 10}, {10, 2, 2}}, "?s ?p ?o", {{{0, 2}, {1, 1}, {2, 10}}, {{0, 10}, {1, 2}, {2, 2}}});
    }
}

TEST_CASE("repeated variables within one triple pattern are rejected", "[query][repeated-variable]") {
    for (const char* query : {"?x 1 ?x", "?x ?x ?o", "?s ?x ?x", "?x ?x ?x"}) {
        INFO("query: " << query);
        REQUIRE_THROWS_AS(test_support::run_all_variants(query), std::invalid_argument);
    }
}

TEST_CASE("Ring indices preserve queries across serialization", "[ring][serialization]") {
    using ring_iterator = cgd::ring::iterator<cgd::ring::index<>, uint8_t, uint64_t>;
    using ring_veo = cgd::ltj::veo::adaptive<ring_iterator, cgd::ring::util::trait_size>;
    REQUIRE(test_support::round_trip_preserves_query<cgd::ring::index<>, ring_iterator, ring_veo>("?x 1 ?y . ?y 1 ?z"));

    using uring_iterator = cgd::ring::unidirectional_iterator<cgd::ring::unidirectional_index<>, uint8_t, uint64_t>;
    using uring_veo = cgd::ltj::veo::adaptive<uring_iterator, cgd::ring::util::trait_size>;
    REQUIRE(test_support::round_trip_preserves_query<cgd::ring::unidirectional_index<>, uring_iterator, uring_veo>("?x 1 ?y . ?y 1 ?z"));

    using compact_ring_iterator = cgd::ring::iterator<cgd::ring::compressed_index, uint8_t, uint64_t>;
    using compact_ring_veo = cgd::ltj::veo::adaptive<compact_ring_iterator, cgd::ring::util::trait_size>;
    REQUIRE(test_support::round_trip_preserves_query<cgd::ring::compressed_index, compact_ring_iterator, compact_ring_veo>(
        "?x 1 ?y . ?y 1 ?z"));

    using select_ring_iterator = cgd::ring::iterator<cgd::ring::plain_index, uint8_t, uint64_t>;
    using select_ring_veo = cgd::ltj::veo::adaptive<select_ring_iterator, cgd::ring::util::trait_size>;
    REQUIRE(test_support::round_trip_preserves_query<cgd::ring::plain_index, select_ring_iterator, select_ring_veo>(
        "?x 1 ?y . ?y 1 ?z"));

    using compact_uring_iterator = cgd::ring::unidirectional_iterator<cgd::ring::compressed_unidirectional_index, uint8_t, uint64_t>;
    using compact_uring_veo = cgd::ltj::veo::adaptive<compact_uring_iterator, cgd::ring::util::trait_size>;
    REQUIRE(test_support::round_trip_preserves_query<cgd::ring::compressed_unidirectional_index, compact_uring_iterator, compact_uring_veo>(
        "?x 1 ?y . ?y 1 ?z"));

    using byte_iterator = cgd::ring::iterator<cgd::ring::byte_index, uint8_t, uint64_t>;
    using byte_veo = cgd::ltj::veo::adaptive<byte_iterator, cgd::ring::util::trait_size>;
    REQUIRE(test_support::round_trip_preserves_query<cgd::ring::byte_index, byte_iterator, byte_veo>(
        "?x 1 ?y . ?y 1 ?z"));

    using hybrid_iterator = cgd::ring::iterator<cgd::ring::hybrid_index, uint8_t, uint64_t>;
    using hybrid_veo = cgd::ltj::veo::adaptive<hybrid_iterator, cgd::ring::util::trait_size>;
    REQUIRE(test_support::round_trip_preserves_query<cgd::ring::hybrid_index, hybrid_iterator, hybrid_veo>(
        "?x 1 ?y . ?y 1 ?z"));
}

TEST_CASE("Ring indices preserve queries across copy and move operations", "[ring][copy][move]") {
    using ring_iterator = cgd::ring::iterator<cgd::ring::index<>, uint8_t, uint64_t>;
    using ring_veo = cgd::ltj::veo::adaptive<ring_iterator, cgd::ring::util::trait_size>;
    REQUIRE(test_support::copy_and_move_preserve_query<cgd::ring::index<>, ring_iterator, ring_veo>("?x 1 ?y . ?y 1 ?z"));

    using uring_iterator = cgd::ring::unidirectional_iterator<cgd::ring::unidirectional_index<>, uint8_t, uint64_t>;
    using uring_veo = cgd::ltj::veo::adaptive<uring_iterator, cgd::ring::util::trait_size>;
    REQUIRE(test_support::copy_and_move_preserve_query<cgd::ring::unidirectional_index<>, uring_iterator, uring_veo>("?x 1 ?y . ?y 1 ?z"));

    using compact_ring_iterator = cgd::ring::iterator<cgd::ring::compressed_index, uint8_t, uint64_t>;
    using compact_ring_veo = cgd::ltj::veo::adaptive<compact_ring_iterator, cgd::ring::util::trait_size>;
    REQUIRE(test_support::copy_and_move_preserve_query<cgd::ring::compressed_index, compact_ring_iterator, compact_ring_veo>(
        "?x 1 ?y . ?y 1 ?z"));

    using select_ring_iterator = cgd::ring::iterator<cgd::ring::plain_index, uint8_t, uint64_t>;
    using select_ring_veo = cgd::ltj::veo::adaptive<select_ring_iterator, cgd::ring::util::trait_size>;
    REQUIRE(test_support::copy_and_move_preserve_query<cgd::ring::plain_index, select_ring_iterator, select_ring_veo>(
        "?x 1 ?y . ?y 1 ?z"));

    using compact_uring_iterator = cgd::ring::unidirectional_iterator<cgd::ring::compressed_unidirectional_index, uint8_t, uint64_t>;
    using compact_uring_veo = cgd::ltj::veo::adaptive<compact_uring_iterator, cgd::ring::util::trait_size>;
    REQUIRE(test_support::copy_and_move_preserve_query<cgd::ring::compressed_unidirectional_index, compact_uring_iterator, compact_uring_veo>(
        "?x 1 ?y . ?y 1 ?z"));

    using byte_iterator = cgd::ring::iterator<cgd::ring::byte_index, uint8_t, uint64_t>;
    using byte_veo = cgd::ltj::veo::adaptive<byte_iterator, cgd::ring::util::trait_size>;
    REQUIRE(test_support::copy_and_move_preserve_query<cgd::ring::byte_index, byte_iterator, byte_veo>(
        "?x 1 ?y . ?y 1 ?z"));

    using hybrid_iterator = cgd::ring::iterator<cgd::ring::hybrid_index, uint8_t, uint64_t>;
    using hybrid_veo = cgd::ltj::veo::adaptive<hybrid_iterator, cgd::ring::util::trait_size>;
    REQUIRE(test_support::copy_and_move_preserve_query<cgd::ring::hybrid_index, hybrid_iterator, hybrid_veo>(
        "?x 1 ?y . ?y 1 ?z"));
}

TEST_CASE("static and dynamic compact tries expose the same navigation", "[trie]") {
    auto data = test_support::motif_graph();
    std::sort(data.begin(), data.end(), cgd::cltj::comparator_order(0));

    std::vector<uint32_t> symbols;
    std::vector<uint64_t> lengths;
    cgd::cltj::helper::sym_level(data, cgd::cltj::spo_orders[0], 0, 3, symbols, lengths);

    cgd::cltj::compact_trie static_trie(symbols, lengths);
    cgd::cltj::compact_trie_dyn<> dynamic_trie(symbols, lengths);

    REQUIRE(static_trie.seq.size() == symbols.size());
    REQUIRE(dynamic_trie.seq.size() == symbols.size() + 1);

    for (uint64_t node = 0; node < symbols.size(); ++node) {
        INFO("node: " << node);
        REQUIRE(static_trie.children(node) == dynamic_trie.children(node));
        REQUIRE(static_trie.first_child(node) == dynamic_trie.first_child(node));
        REQUIRE(test_support::children_values(static_trie, node) == test_support::children_values(dynamic_trie, node));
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
        require_iterator_contract<cgd::cltj::index, cgd::cltj::iterator<cgd::cltj::index, uint8_t, uint64_t>>();
    }
    SECTION("dynamic full trie") {
        require_iterator_contract<cgd::cltj::dynamic_index,
                                  cgd::cltj::dynamic_iterator<cgd::cltj::dynamic_index, uint8_t, uint64_t>>();
    }
    SECTION("static meta-trie") {
        require_iterator_contract<cgd::cltj::metatrie_index,
                                  cgd::cltj::metatrie_iterator<cgd::cltj::metatrie_index, uint8_t, uint64_t>>();
    }
    SECTION("dynamic meta-trie") {
        require_iterator_contract<cgd::cltj::dynamic_metatrie_index,
                                  cgd::cltj::dynamic_metatrie_iterator<cgd::cltj::dynamic_metatrie_index, uint8_t, uint64_t>>();
    }
}

TEST_CASE("static LTJ fixed-one subtree sizes match triple counts", "[iterator][subtree]") {
    SECTION("static full trie") {
        require_fixed_one_subtree_sizes<cgd::cltj::index,
                                        cgd::cltj::iterator<cgd::cltj::index, uint8_t, uint64_t>>();
    }
    SECTION("static meta-trie") {
        require_fixed_one_subtree_sizes<
            cgd::cltj::metatrie_index,
            cgd::cltj::metatrie_iterator<cgd::cltj::metatrie_index, uint8_t, uint64_t>>();
    }
}
