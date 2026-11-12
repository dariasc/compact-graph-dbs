#include <cgd/ring.hpp>
#include <cgd/ltj/algorithm.hpp>
#include <cgd/ltj/veo/adaptive.hpp>
#include <cgd/rdf/parse.hpp>

#include <chrono>
#include <iomanip>
#include <iostream>
#include <numeric>
#include <random>
#include <string>
#include <vector>

#if defined(__x86_64__) || defined(_M_X64)
#include <x86intrin.h>
#endif

namespace {

// 128 MiB buffer to thoroughly flush the 96 MiB L3 cache before every query execution
constexpr size_t CACHE_FLUSH_SIZE = 128 * 1024 * 1024;
std::vector<uint8_t> g_flush_buffer(CACHE_FLUSH_SIZE, 0);

void flush_cpu_cache() {
    volatile uint8_t* ptr = g_flush_buffer.data();
    for (size_t i = 0; i < CACHE_FLUSH_SIZE; i += 64) {
        ptr[i] += 1;
    }
#if defined(__x86_64__) || defined(_M_X64)
    _mm_mfence();
#endif
}

template <class Tuple>
struct count_sink {
    uint64_t count = 0;
    inline void add(const Tuple&) {
        ++count;
    }
    inline uint64_t size() const {
        return count;
    }
};

std::vector<cgd::rdf::triple> generate_synthetic_bgp_graph(uint32_t num_nodes, uint32_t num_triples) {
    std::cout << "Generating synthetic BGP graph: " << num_nodes << " nodes, "
              << num_triples << " triples with skewed partition structure..." << std::endl;

    std::vector<cgd::rdf::triple> triples;
    triples.reserve(num_triples);
    std::mt19937_64 rng(42);

    // Divide alphabet into 4 distinct quadrants:
    // Q0: [1, N/4]
    // Q1: [N/4 + 1, N/2]
    // Q2: [N/2 + 1, 3N/4]
    // Q3: [3N/4 + 1, N]
    const uint32_t q_size = num_nodes / 4;
    auto q_start = [q_size](uint32_t q) { return q * q_size + 1; };
    auto q_end = [q_size](uint32_t q) { return (q + 1) * q_size; };

    std::uniform_int_distribution<uint32_t> dist_all(1, num_nodes);
    std::uniform_int_distribution<uint32_t> dist_q0(q_start(0), q_end(0));
    std::uniform_int_distribution<uint32_t> dist_q1(q_start(1), q_end(1));
    std::uniform_int_distribution<uint32_t> dist_q2(q_start(2), q_end(2));
    std::uniform_int_distribution<uint32_t> dist_q3(q_start(3), q_end(3));

    // Predicate 1: Background connectivity across all nodes (~40% of triples)
    uint32_t p1_count = num_triples * 4 / 10;
    for (uint32_t i = 0; i < p1_count; ++i) {
        triples.push_back({dist_all(rng), 1, dist_all(rng)});
    }

    // Predicate 2: Directed edges strictly from Q0 -> Q1 (~20% of triples)
    uint32_t p2_count = num_triples * 2 / 10;
    for (uint32_t i = 0; i < p2_count; ++i) {
        triples.push_back({dist_q0(rng), 2, dist_q1(rng)});
    }

    // Predicate 3: Directed edges strictly from Q1 -> Q2 (~20% of triples)
    uint32_t p3_count = num_triples * 2 / 10;
    for (uint32_t i = 0; i < p3_count; ++i) {
        triples.push_back({dist_q1(rng), 3, dist_q2(rng)});
    }

    // Predicate 4: Directed edges strictly from Q2 -> Q0 (~20% of triples, closing triangles)
    uint32_t p4_count = num_triples - p1_count - p2_count - p3_count;
    for (uint32_t i = 0; i < p4_count; ++i) {
        triples.push_back({dist_q2(rng), 4, dist_q0(rng)});
    }

    std::cout << "Done generating " << triples.size() << " triples." << std::endl;
    return triples;
}

struct bench_result {
    double time_ms = 0.0;
    uint64_t count = 0;
};

template <class Iterator, class Index>
bench_result run_adaptive(Index& index, const std::vector<cgd::ltj::triple_pattern>& query) {
    using veo_type = cgd::ltj::veo::adaptive<Iterator, cgd::ring::util::trait_size>;
    flush_cpu_cache();
    auto start = std::chrono::high_resolution_clock::now();
    cgd::ltj::algorithm<Iterator, veo_type> algo(&query, &index);
    count_sink<typename cgd::ltj::algorithm<Iterator, veo_type>::tuple_type> sink;
    algo.join(sink);
    auto end = std::chrono::high_resolution_clock::now();
    double ms = std::chrono::duration<double, std::milli>(end - start).count();
    return {ms, sink.count};
}

template <class Index>
bench_result run_iring(Index& index, const std::vector<cgd::ltj::triple_pattern>& query) {
    using algo_type = cgd::ring::iring_algorithm<Index, 3>;
    flush_cpu_cache();
    auto start = std::chrono::high_resolution_clock::now();
    algo_type algo(&query, &index);
    count_sink<typename algo_type::tuple_type> sink;
    algo.join(sink);
    auto end = std::chrono::high_resolution_clock::now();
    double ms = std::chrono::duration<double, std::milli>(end - start).count();
    return {ms, sink.count};
}

template <class Index>
bench_result run_iuring(Index& index, const std::vector<cgd::ltj::triple_pattern>& query) {
    using algo_type = cgd::ring::iuring_algorithm<Index, 3>;
    flush_cpu_cache();
    auto start = std::chrono::high_resolution_clock::now();
    algo_type algo(&query, &index);
    count_sink<typename algo_type::tuple_type> sink;
    algo.join(sink);
    auto end = std::chrono::high_resolution_clock::now();
    double ms = std::chrono::duration<double, std::milli>(end - start).count();
    return {ms, sink.count};
}


template <class Index>
bench_result run_iring_global(Index& index, const std::vector<cgd::ltj::triple_pattern>& query) {
    using algo_type = cgd::ring::iring_global_algorithm<Index, 3>;
    flush_cpu_cache();
    auto start = std::chrono::high_resolution_clock::now();
    algo_type algo(&query, &index);
    count_sink<typename algo_type::tuple_type> sink;
    algo.join(sink);
    auto end = std::chrono::high_resolution_clock::now();
    double ms = std::chrono::duration<double, std::milli>(end - start).count();
    return {ms, sink.count};
}

template <class Index>
bench_result run_iuring_global(Index& index, const std::vector<cgd::ltj::triple_pattern>& query) {
    using algo_type = cgd::ring::iuring_global_algorithm<Index, 3>;
    flush_cpu_cache();
    auto start = std::chrono::high_resolution_clock::now();
    algo_type algo(&query, &index);
    count_sink<typename algo_type::tuple_type> sink;
    algo.join(sink);
    auto end = std::chrono::high_resolution_clock::now();
    double ms = std::chrono::duration<double, std::milli>(end - start).count();
    return {ms, sink.count};
}

} // namespace

int main(int argc, char** argv) {
    uint32_t num_nodes = 300000;
    uint32_t num_triples = 600000;
    if (argc > 1) {
        num_triples = std::stoul(argv[1]);
        num_nodes = num_triples / 2;
    }

    std::cout << "========================================================================\n"
              << "  BGP Synthetic Cold-DRAM Benchmark: Adaptive VEO vs IRing\n"
              << "========================================================================\n"
              << "Graph size: " << num_nodes << " nodes, " << num_triples << " triples\n"
              << "Cold DRAM test: 128 MiB CPU cache flush before every query\n"
              << "Alphabet partition depth: k = 3 (8 buckets)\n"
              << "------------------------------------------------------------------------" << std::endl;

    auto triples = generate_synthetic_bgp_graph(num_nodes, num_triples);

    std::cout << "\nBuilding Index Layouts..." << std::endl;
    auto t0 = std::chrono::high_resolution_clock::now();

    auto d_ring = triples;
    cgd::ring::index<> ring_idx(d_ring);

    auto d_bring = triples;
    cgd::ring::byte_index bring_idx(d_bring);

    auto d_hring = triples;
    cgd::ring::hybrid_index hring_idx(d_hring);

    auto d_buring = triples;
    cgd::ring::byte_unidirectional_index buring_idx(d_buring);

    auto d_huring = triples;
    cgd::ring::hybrid_unidirectional_index huring_idx(d_huring);

    auto t1 = std::chrono::high_resolution_clock::now();
    std::cout << "All indices built in "
              << std::chrono::duration<double>(t1 - t0).count() << " s\n" << std::endl;

    struct query_desc {
        std::string name;
        std::string sparql;
    };

    std::vector<query_desc> queries = {
        {"Q1 (Cycle / Triangle: ?x:2 ?y . ?y:3 ?z . ?z:4 ?x)",
         "?x 2 ?y . ?y 3 ?z . ?z 4 ?x"},
        {"Q2 (Skewed Star: ?x:1 ?y . ?x:2 ?z . ?z:3 ?w)",
         "?x 1 ?y . ?x 2 ?z . ?z 3 ?w"},
        {"Q3 (Disjoint Partitions: ?x:2 ?y . ?x:4 ?z . ?y:3 ?w)",
         "?x 2 ?y . ?x 4 ?z . ?y 3 ?w"},
        {"Q4 (Dense Diamond: ?x:1 ?y . ?y:2 ?z . ?x:3 ?w . ?w:4 ?z)",
         "?x 1 ?y . ?y 2 ?z . ?x 3 ?w . ?w 4 ?z"},
    };

    for (const auto& q : queries) {
        std::cout << "========================================================================\n"
                  << "Running: " << q.name << "\n"
                  << "Query: " << q.sparql << "\n"
                  << "------------------------------------------------------------------------" << std::endl;
        auto parsed_query = cgd::rdf::ids::get_query(q.sparql);

        using ring_iter = cgd::ring::ring_iterator<cgd::ring::index<>>;
        using bring_iter = cgd::ring::ring_iterator<cgd::ring::byte_index>;
        using hring_iter = cgd::ring::ring_iterator<cgd::ring::hybrid_index>;
        using buring_iter = cgd::ring::uring_iterator<cgd::ring::byte_unidirectional_index>;
        using huring_iter = cgd::ring::uring_iterator<cgd::ring::hybrid_unidirectional_index>;

        // 1. Ring (binary)
        auto r_ring_adap = run_adaptive<ring_iter>(ring_idx, parsed_query);
        auto r_ring_ir_glob = run_iring_global(ring_idx, parsed_query);
        auto r_ring_ir_adap = run_iring(ring_idx, parsed_query);

        // 2. b-Ring (byte)
        auto r_bring_adap = run_adaptive<bring_iter>(bring_idx, parsed_query);
        auto r_bring_ir_glob = run_iring_global(bring_idx, parsed_query);
        auto r_bring_ir_adap = run_iring(bring_idx, parsed_query);

        // 3. h-Ring (hybrid)
        auto r_hring_adap = run_adaptive<hring_iter>(hring_idx, parsed_query);
        auto r_hring_ir_glob = run_iring_global(hring_idx, parsed_query);
        auto r_hring_ir_adap = run_iring(hring_idx, parsed_query);

        // 4. b-uRing (unidirectional byte)
        auto r_buring_adap = run_adaptive<buring_iter>(buring_idx, parsed_query);
        auto r_buring_ir_glob = run_iuring_global(buring_idx, parsed_query);
        auto r_buring_ir_adap = run_iuring(buring_idx, parsed_query);

        // 5. h-uRing (unidirectional hybrid)
        auto r_huring_adap = run_adaptive<huring_iter>(huring_idx, parsed_query);
        auto r_huring_ir_glob = run_iuring_global(huring_idx, parsed_query);
        auto r_huring_ir_adap = run_iuring(huring_idx, parsed_query);

        std::cout << std::fixed << std::setprecision(2);
        std::cout << std::setw(14) << "Layout"
                  << std::setw(15) << "Adaptive (ms)"
                  << std::setw(16) << "IRing-Glob (ms)"
                  << std::setw(16) << "IRing-Adap (ms)"
                  << std::setw(13) << "Spdup(Glob)"
                  << std::setw(13) << "Spdup(Adap)"
                  << std::setw(12) << "Results" << "\n";
        std::cout << "--------------------------------------------------------------------------------------------------\n";

        auto print_row = [](const std::string& name, const bench_result& adap,
                            const bench_result& ir_glob, const bench_result& ir_adap) {
            double sp_glob = (ir_glob.time_ms > 0.0) ? (adap.time_ms / ir_glob.time_ms) : 0.0;
            double sp_adap = (ir_adap.time_ms > 0.0) ? (adap.time_ms / ir_adap.time_ms) : 0.0;
            std::cout << std::setw(14) << name
                      << std::setw(15) << adap.time_ms
                      << std::setw(16) << ir_glob.time_ms
                      << std::setw(16) << ir_adap.time_ms
                      << std::setw(12) << sp_glob << "x"
                      << std::setw(12) << sp_adap << "x"
                      << std::setw(12) << ir_glob.count << "\n";
        };

        print_row("ring (bin)", r_ring_adap, r_ring_ir_glob, r_ring_ir_adap);
        print_row("b-ring (byte)", r_bring_adap, r_bring_ir_glob, r_bring_ir_adap);
        print_row("h-ring (hyb)", r_hring_adap, r_hring_ir_glob, r_hring_ir_adap);
        print_row("b-uring", r_buring_adap, r_buring_ir_glob, r_buring_ir_adap);
        print_row("h-uring", r_huring_adap, r_huring_ir_glob, r_huring_ir_adap);
        std::cout << "\n";
    }

    return 0;
}
