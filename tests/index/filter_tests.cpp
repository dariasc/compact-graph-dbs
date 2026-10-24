#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <vector>

#include <cgd/core/filter.hpp>
#include <cgd/ring/index.hpp>
#include <cgd/cltj/index/compact.hpp>
#include <cgd/cltj/query/iterator.hpp>
#include <cgd/rpq/algorithm.hpp>
#include <cgd/crpq/algorithm.hpp>

namespace {

std::vector<cgd::rdf::triple> sample_graph() {
    return {
        {{1, 1, 2}},
        {{2, 1, 3}},
        {{3, 1, 1}},
        {{1, 2, 4}},
        {{4, 1, 3}},
        {{2, 2, 5}},
        {{5, 1, 6}}
    };
}

} // namespace

TEST_CASE("membership_filter correctly identifies inserted pairs and triples", "[index][filter]") {
    cgd::membership_filter filter;
    REQUIRE(filter.empty());
    REQUIRE(filter.contains2(1, 2)); // Uninitialized filter passes all
    REQUIRE(filter.contains3(1, 2, 3));

    // Build pairs
    filter.build_pairs({{10, 20}, {30, 40}, {50, 60}});
    REQUIRE_FALSE(filter.empty());
    REQUIRE(filter.size_bytes() > 0);

    REQUIRE(filter.contains2(10, 20));
    REQUIRE(filter.contains2(30, 40));
    REQUIRE(filter.contains2(50, 60));
    REQUIRE_FALSE(filter.contains2(20, 10)); // Direction sensitive
    REQUIRE_FALSE(filter.contains2(100, 200));

    // Build triples
    cgd::membership_filter triple_filter;
    triple_filter.build_triples({{{10, 20, 30}}, {{40, 50, 60}}});
    REQUIRE_FALSE(triple_filter.empty());
    REQUIRE(triple_filter.contains3(10, 20, 30));
    REQUIRE(triple_filter.contains3(40, 50, 60));
    REQUIRE_FALSE(triple_filter.contains3(30, 20, 10));
    REQUIRE_FALSE(triple_filter.contains3(99, 99, 99));
}

TEST_CASE("filter compile-time traits detect presence and absence of filters", "[index][filter][traits]") {
    // 1. Raw indices have no filters (proves zero-cost guarantee at compile time)
    STATIC_REQUIRE_FALSE(cgd::has_sp_filter_v<cgd::ring::index<>>);
    STATIC_REQUIRE_FALSE(cgd::has_po_filter_v<cgd::ring::index<>>);
    STATIC_REQUIRE_FALSE(cgd::has_so_filter_v<cgd::ring::index<>>);
    STATIC_REQUIRE_FALSE(cgd::has_spo_filter_v<cgd::ring::index<>>);

    STATIC_REQUIRE_FALSE(cgd::has_sp_filter_v<cgd::cltj::index>);
    STATIC_REQUIRE_FALSE(cgd::has_po_filter_v<cgd::cltj::index>);
    STATIC_REQUIRE_FALSE(cgd::has_so_filter_v<cgd::cltj::index>);
    STATIC_REQUIRE_FALSE(cgd::has_spo_filter_v<cgd::cltj::index>);

    // 2. Decorator with sp_po_filters enables only SP and PO
    using RingSPPO = cgd::filtered_index<cgd::ring::index<>, cgd::sp_po_filters>;
    STATIC_REQUIRE(cgd::has_sp_filter_v<RingSPPO>);
    STATIC_REQUIRE(cgd::has_po_filter_v<RingSPPO>);
    STATIC_REQUIRE_FALSE(cgd::has_so_filter_v<RingSPPO>);
    STATIC_REQUIRE_FALSE(cgd::has_spo_filter_v<RingSPPO>);

    // 3. Decorator with all_four_filters enables all 4
    using RingAll = cgd::filtered_index<cgd::ring::index<>, cgd::all_four_filters>;
    STATIC_REQUIRE(cgd::has_sp_filter_v<RingAll>);
    STATIC_REQUIRE(cgd::has_po_filter_v<RingAll>);
    STATIC_REQUIRE(cgd::has_so_filter_v<RingAll>);
    STATIC_REQUIRE(cgd::has_spo_filter_v<RingAll>);
}

TEST_CASE("filtered_index reproduces exact RPQ query answers with pruning active", "[index][filter][rpq]") {
    auto data = sample_graph();
    cgd::ring::index<> raw_ring(data);
    cgd::filtered_index<cgd::ring::index<>, cgd::all_four_filters> filt_ring(data);

    REQUIRE(filt_ring.filter_footprint_bytes() > 0);
    REQUIRE(filt_ring.filter_sp().contains2(1, 1));
    REQUIRE(filt_ring.filter_po().contains2(1, 2));
    REQUIRE_FALSE(filt_ring.filter_sp().contains2(1, 999));

    const std::string query = "(<p>|<q>)*";
    const cgd::rpq::automaton::predicate_map_type preds = {{"<p>", 1}, {"<q>", 2}};

    cgd::rpq::algorithm<cgd::ring::index<>> raw_algo(raw_ring, query, preds);
    cgd::rpq::algorithm<decltype(filt_ring)> filt_algo(filt_ring, query, preds);

    for (const auto strat : {cgd::rpq::evaluation::nodewise, cgd::rpq::evaluation::selective}) {
        cgd::rpq::options opts;
        opts.strategy = strat;

        auto raw_res = raw_algo.query(cgd::rpq::term::constant(1), cgd::rpq::term::variable(0), opts);
        auto filt_res = filt_algo.query(cgd::rpq::term::constant(1), cgd::rpq::term::variable(0), opts);

        std::sort(raw_res.pairs.begin(), raw_res.pairs.end());
        std::sort(filt_res.pairs.begin(), filt_res.pairs.end());

        REQUIRE(raw_res.pairs == filt_res.pairs);
        REQUIRE(raw_res.status == filt_res.status);
    }
}

TEST_CASE("filtered_index integrates with CRPQ join and ground verification", "[index][filter][crpq]") {
    auto data = sample_graph();
    using FilteredCLTJ = cgd::filtered_index<cgd::cltj::index, cgd::all_four_filters>;
    FilteredCLTJ index(data);

    using iterator_type = cgd::cltj::iterator<FilteredCLTJ, uint8_t, uint64_t>;
    using algorithm_type = cgd::crpq::algorithm<FilteredCLTJ, iterator_type>;

    struct result_sink {
        std::vector<typename algorithm_type::tuple_type> tuples;
        void add(const typename algorithm_type::tuple_type& tuple) {
            tuples.push_back(tuple);
        }
        std::size_t size() const {
            return tuples.size();
        }
    };

    cgd::crpq::query q{
        cgd::crpq::path_pattern{cgd::ltj::term_pattern{1, false}, "<p>", cgd::ltj::term_pattern{0, true}},
        cgd::crpq::path_pattern{cgd::ltj::term_pattern{0, true}, "<p>", cgd::ltj::term_pattern{1, true}}
    };

    cgd::crpq::compiled_query plan(q, {{"<p>", 1}, {"<q>", 2}});
    algorithm_type algo(std::move(plan), index);

    result_sink results;
    algo.join(results);

    REQUIRE_FALSE(results.tuples.empty());
}

