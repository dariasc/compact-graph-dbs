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

struct bench_sink {
    size_t count = 0;
    template <typename T>
    void add(const T&) { count++; }
    size_t size() const { return count; }
};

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

TEST_CASE("benchmark filter impact on RPQ and LTJ queries", "[.benchmark]") {
    // Generate a synthetic graph (20,000 nodes, 100,000 edges, 20 predicates)
    constexpr size_t NUM_NODES = 20000;
    constexpr size_t NUM_EDGES = 100000;
    constexpr size_t NUM_PREDS = 20;

    std::mt19937_64 rng(42);
    std::uniform_int_distribution<uint32_t> node_dist(1, NUM_NODES);
    std::uniform_int_distribution<uint32_t> pred_dist(1, NUM_PREDS);

    std::vector<cgd::rdf::triple> data;
    data.reserve(NUM_EDGES);
    for (size_t i = 0; i < NUM_EDGES; ++i) {
        data.push_back({{node_dist(rng), pred_dist(rng), node_dist(rng)}});
    }
    std::sort(data.begin(), data.end());
    data.erase(std::unique(data.begin(), data.end()), data.end());

    // 1. Ring Index: RPQ Benchmark
    using RawRing = cgd::ring::index<>;
    using FilteredRing = cgd::filtered_index<RawRing, cgd::all_four_filters>;

    RawRing raw_ring(data);
    FilteredRing filt_ring(data);

    std::cout << "\n================ RPQ Benchmark (200 random start nodes) ================" << std::endl;
    const std::string query = "(<p1>|<p2>)*";
    const cgd::rpq::automaton::predicate_map_type preds = {{"<p1>", 1}, {"<p2>", 2}};

    cgd::rpq::algorithm<RawRing> raw_rpq(raw_ring, query, preds);
    cgd::rpq::algorithm<FilteredRing> filt_rpq(filt_ring, query, preds);

    for (const auto strat : {cgd::rpq::evaluation::selective, cgd::rpq::evaluation::nodewise}) {
        const std::string strat_name = (strat == cgd::rpq::evaluation::selective) ? "selective" : "nodewise";
        cgd::rpq::options opts;
        opts.strategy = strat;

        constexpr size_t NUM_QUERIES = 2000;
        std::mt19937 q_rng(123);
        std::uniform_int_distribution<uint32_t> start_dist(1, NUM_NODES);

        // Raw
        size_t raw_res_count = 0;
        auto t0 = std::chrono::high_resolution_clock::now();
        for (size_t q = 0; q < NUM_QUERIES; ++q) {
            uint32_t src = start_dist(q_rng);
            auto res = raw_rpq.query(cgd::rpq::term::constant(src), cgd::rpq::term::variable(0), opts);
            raw_res_count += res.pairs.size();
        }
        auto t1 = std::chrono::high_resolution_clock::now();
        double raw_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();

        // Filtered
        q_rng.seed(123);
        size_t filt_res_count = 0;
        t0 = std::chrono::high_resolution_clock::now();
        for (size_t q = 0; q < NUM_QUERIES; ++q) {
            uint32_t src = start_dist(q_rng);
            auto res = filt_rpq.query(cgd::rpq::term::constant(src), cgd::rpq::term::variable(0), opts);
            filt_res_count += res.pairs.size();
        }
        t1 = std::chrono::high_resolution_clock::now();
        double filt_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();

        REQUIRE(raw_res_count == filt_res_count);
        double speedup = raw_ms / filt_ms;
        std::cout << "RPQ Strategy [" << strat_name << "]:\n"
                  << "  Raw Index:      " << std::fixed << std::setprecision(2) << raw_ms << " ms ("
                  << (raw_ms / NUM_QUERIES) << " ms/q)\n"
                  << "  Filtered Index: " << filt_ms << " ms ("
                  << (filt_ms / NUM_QUERIES) << " ms/q)\n"
                  << "  Speedup:        " << std::setprecision(2) << speedup << "x ("
                  << ((raw_ms - filt_ms) / raw_ms * 100.0) << "% runtime reduction)\n" << std::endl;
    }

    // 2. CLTJ Index: CRPQ/LTJ Join Benchmark
    using RawCLTJ = cgd::cltj::index;
    using FilteredCLTJ = cgd::filtered_index<RawCLTJ, cgd::all_four_filters>;

    RawCLTJ raw_cltj(data);
    FilteredCLTJ filt_cltj(data);

    using raw_it_type = cgd::cltj::iterator<RawCLTJ, uint8_t, uint64_t>;
    using filt_it_type = cgd::cltj::iterator<FilteredCLTJ, uint8_t, uint64_t>;
    using raw_algo_type = cgd::crpq::algorithm<RawCLTJ, raw_it_type>;
    using filt_algo_type = cgd::crpq::algorithm<FilteredCLTJ, filt_it_type>;

    std::cout << "================ CRPQ/LTJ Join Benchmark (50 iterations) ================" << std::endl;
    cgd::crpq::query q{
        cgd::crpq::path_pattern{cgd::ltj::term_pattern{100, false}, "<p1>", cgd::ltj::term_pattern{0, true}},
        cgd::crpq::path_pattern{cgd::ltj::term_pattern{0, true}, "<p2>", cgd::ltj::term_pattern{1, true}}
    };

    cgd::crpq::compiled_query raw_plan(q, {{"<p1>", 1}, {"<p2>", 2}});
    cgd::crpq::compiled_query filt_plan(q, {{"<p1>", 1}, {"<p2>", 2}});

    raw_algo_type raw_crpq(std::move(raw_plan), raw_cltj);
    filt_algo_type filt_crpq(std::move(filt_plan), filt_cltj);

    constexpr size_t N_RUNS = 10000;

    auto t0 = std::chrono::high_resolution_clock::now();
    size_t raw_total = 0;
    for (size_t r = 0; r < N_RUNS; ++r) {
        bench_sink sink;
        raw_crpq.join(sink);
        raw_total += sink.size();
    }
    auto t1 = std::chrono::high_resolution_clock::now();
    double raw_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();

    t0 = std::chrono::high_resolution_clock::now();
    size_t filt_total = 0;
    for (size_t r = 0; r < N_RUNS; ++r) {
        bench_sink sink;
        filt_crpq.join(sink);
        filt_total += sink.size();
    }
    t1 = std::chrono::high_resolution_clock::now();
    double filt_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();

    REQUIRE(raw_total == filt_total);
    double speedup = raw_ms / filt_ms;
    std::cout << "CRPQ/LTJ Join (2-hop path):\n"
              << "  Raw Index:      " << std::fixed << std::setprecision(2) << raw_ms << " ms ("
              << (raw_ms / N_RUNS) << " ms/join)\n"
              << "  Filtered Index: " << filt_ms << " ms ("
              << (filt_ms / N_RUNS) << " ms/join)\n"
              << "  Speedup:        " << std::setprecision(2) << speedup << "x ("
              << ((raw_ms - filt_ms) / raw_ms * 100.0) << "% runtime reduction)\n"
              << "========================================================================\n" << std::endl;
}

