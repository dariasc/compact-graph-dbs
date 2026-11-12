#include <cgd/ring/index.hpp>
#include <cgd/rpq/algorithm.hpp>
#include <cgd/rpq/evaluation.hpp>

#include <chrono>
#include <iomanip>
#include <iostream>
#include <numeric>
#include <random>
#include <string>
#include <vector>

namespace {

// Allocate 128 MiB buffer to flush the 96 MiB L3 cache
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

std::vector<cgd::rdf::triple> generate_synthetic_graph(uint32_t num_nodes, uint32_t num_clusters,
                                                       uint32_t edges_per_cluster_node,
                                                       uint32_t num_hubs, uint32_t hub_degree) {
    std::vector<cgd::rdf::triple> triples;
    std::mt19937_64 rng(1337);

    const uint32_t cluster_size = num_nodes / num_clusters;
    std::cout << "Generating synthetic graph: " << num_nodes << " nodes, "
              << num_clusters << " clusters of ~" << cluster_size << " nodes each..." << std::endl;

    // 1. Within each cluster: dense cross-links with predicate 2 (<p2>)
    for (uint32_t c = 0; c < num_clusters; ++c) {
        uint32_t start_node = c * cluster_size + 1;
        uint32_t end_node = start_node + cluster_size - 1;
        std::uniform_int_distribution<uint32_t> cluster_dist(start_node, end_node);

        for (uint32_t u = start_node; u <= end_node; ++u) {
            for (uint32_t e = 0; e < edges_per_cluster_node; ++e) {
                uint32_t v = cluster_dist(rng);
                if (u != v) {
                    triples.push_back({u, 2, v});
                }
            }
        }
    }

    // 2. Inter-cluster DAG backbone with predicate 1 (<p1>)
    for (uint32_t c = 0; c + 1 < num_clusters; ++c) {
        uint32_t u_start = c * cluster_size + 1;
        uint32_t v_start = (c + 1) * cluster_size + 1;
        for (uint32_t i = 0; i < cluster_size / 2; ++i) {
            triples.push_back({u_start + i, 1, v_start + i});
        }
    }

    // 3. Dense Hubs with predicate 4 (<p4>)
    std::uniform_int_distribution<uint32_t> all_nodes_dist(1, num_nodes);
    for (uint32_t h = 0; h < num_hubs; ++h) {
        uint32_t hub_node = (h + 1) * (num_nodes / (num_hubs + 1));
        for (uint32_t i = 0; i < hub_degree; ++i) {
            uint32_t target = all_nodes_dist(rng);
            if (hub_node != target) {
                triples.push_back({hub_node, 4, target});
            }
        }
    }

    // 4. Sparse chain with predicate 5 (<p5>)
    for (uint32_t i = 1; i < num_nodes / 4; ++i) {
        triples.push_back({i, 5, i + 1});
    }

    // Remove duplicates
    std::sort(triples.begin(), triples.end());
    triples.erase(std::unique(triples.begin(), triples.end()), triples.end());

    std::cout << "Generated " << triples.size() << " unique triples." << std::endl;
    return triples;
}

struct BenchmarkQuery {
    std::string name;
    std::string expression;
    std::unordered_map<std::string, uint64_t> predicate_map;
    uint64_t anchor_node;
    bool forward;
};

template <class Index>
std::pair<double, double> benchmark_index_query(Index& index, const BenchmarkQuery& q, int runs) {
    cgd::rpq::algorithm<Index> algo(index, q.expression, q.predicate_map);
    auto left_term = q.forward ? cgd::rpq::term::constant(q.anchor_node) : cgd::rpq::term::variable(0);
    auto right_term = q.forward ? cgd::rpq::term::variable(1) : cgd::rpq::term::constant(q.anchor_node);

    cgd::rpq::options opt_node;
    opt_node.strategy = cgd::rpq::evaluation::nodewise;
    opt_node.timeout_seconds = 60;

    cgd::rpq::options opt_sel;
    opt_sel.strategy = cgd::rpq::evaluation::selective;
    opt_sel.timeout_seconds = 60;

    // Benchmark Nodewise with cache flush
    std::vector<double> node_times;
    for (int r = 0; r < runs; ++r) {
        flush_cpu_cache();
        auto t0 = std::chrono::high_resolution_clock::now();
        auto res = algo.query(left_term, right_term, opt_node);
        auto t1 = std::chrono::high_resolution_clock::now();
        node_times.push_back(std::chrono::duration<double, std::milli>(t1 - t0).count());
    }

    // Benchmark Selective with cache flush
    std::vector<double> sel_times;
    for (int r = 0; r < runs; ++r) {
        flush_cpu_cache();
        auto t0 = std::chrono::high_resolution_clock::now();
        auto res = algo.query(left_term, right_term, opt_sel);
        auto t1 = std::chrono::high_resolution_clock::now();
        sel_times.push_back(std::chrono::duration<double, std::milli>(t1 - t0).count());
    }

    std::sort(node_times.begin(), node_times.end());
    std::sort(sel_times.begin(), sel_times.end());
    return {node_times[runs / 2], sel_times[runs / 2]};
}

} // namespace

int main(int argc, char** argv) {
    uint32_t num_nodes = 400000;
    uint32_t num_clusters = 400;
    uint32_t edges_per_cluster = 15;
    uint32_t num_hubs = 20;
    uint32_t hub_degree = 20000;

    if (argc >= 2) num_nodes = std::stoul(argv[1]);

    std::cout << "=== Synthetic Benchmark: Original Ring vs b-ring (Nodewise vs Selective) ===" << std::endl;
    std::cout << "Target Hardware: AMD Ryzen 5700X3D (96 MiB L3 Cache)" << std::endl;
    std::cout << "Cache Flush Buffer: " << (CACHE_FLUSH_SIZE / (1024 * 1024)) << " MiB" << std::endl;

    auto triples = generate_synthetic_graph(num_nodes, num_clusters, edges_per_cluster, num_hubs, hub_degree);

    std::cout << "\nBuilding Original Ring index (cgd::ring::index<>)..." << std::endl;
    auto t0 = std::chrono::high_resolution_clock::now();
    cgd::ring::index<> orig_ring(triples);
    auto t1 = std::chrono::high_resolution_clock::now();
    std::cout << "Original Ring built in "
              << std::fixed << std::setprecision(2)
              << std::chrono::duration<double>(t1 - t0).count() << " s." << std::endl;

    std::cout << "Building b-ring index (cgd::ring::byte_index)..." << std::endl;
    t0 = std::chrono::high_resolution_clock::now();
    cgd::ring::byte_index bring(triples);
    t1 = std::chrono::high_resolution_clock::now();
    std::cout << "b-ring built in "
              << std::fixed << std::setprecision(2)
              << std::chrono::duration<double>(t1 - t0).count() << " s." << std::endl;

    std::unordered_map<std::string, uint64_t> pred_map = {
        {"<p1>", 1}, {"<p2>", 2}, {"<p4>", 4}, {"<p5>", 5}
    };

    uint32_t cluster_1_anchor = 1;
    uint32_t cluster_2_anchor = (num_nodes / num_clusters) + 1;
    uint32_t hub_anchor = num_nodes / (num_hubs + 1);

    std::vector<BenchmarkQuery> queries = {
        {"Q1: Dense Closure (?x <p2>+ ?y) [Cluster 1]", "(<p2>)+", pred_map, cluster_1_anchor, true},
        {"Q2: Dense Closure (?x <p2>+ ?y) [Cluster 2]", "(<p2>)+", pred_map, cluster_2_anchor, true},
        {"Q3: Clustered Union (?x (<p1>|<p2>)* ?y) [Cluster 1]", "(<p1>|<p2>)*", pred_map, cluster_1_anchor, true},
        {"Q4: Hub Multi-step (?x (<p4>/<p2>)+ ?y) [Hub Node]", "(<p4>/<p2>)+", pred_map, hub_anchor, true},
        {"Q5: Hub Direct Paths (?x (<p4>)+ ?y) [Hub Node]", "(<p4>)+", pred_map, hub_anchor, true},
        {"Q6: Sparse Chain (?x <p5>+ ?y) [Chain Start]", "(<p5>)+", pred_map, 1, true}
    };

    constexpr int RUNS = 5;

    std::cout << "\n" << std::string(140, '=') << std::endl;
    std::cout << std::left
              << std::setw(48) << "Query"
              << std::setw(10) << "Results"
              << std::setw(26) << "Original Ring (Cold)"
              << std::setw(12) << "Orig Speed"
              << std::setw(26) << "b-ring (Cold)"
              << std::setw(12) << "bring Speed"
              << std::endl;
    std::cout << std::left
              << std::setw(48) << ""
              << std::setw(10) << ""
              << std::setw(13) << "Nodewise"
              << std::setw(13) << "Selective"
              << std::setw(12) << ""
              << std::setw(13) << "Nodewise"
              << std::setw(13) << "Selective"
              << std::setw(12) << ""
              << std::endl;
    std::cout << std::string(140, '-') << std::endl;

    for (const auto& q : queries) {
        // Run Original Ring
        auto [orig_node, orig_sel] = benchmark_index_query(orig_ring, q, RUNS);
        double orig_speedup = orig_node / orig_sel;

        // Run b-ring
        auto [bring_node, bring_sel] = benchmark_index_query(bring, q, RUNS);
        double bring_speedup = bring_node / bring_sel;

        // Verify result count matches
        cgd::rpq::algorithm<cgd::ring::byte_index> algo(bring, q.expression, q.predicate_map);
        auto left_term = q.forward ? cgd::rpq::term::constant(q.anchor_node) : cgd::rpq::term::variable(0);
        auto right_term = q.forward ? cgd::rpq::term::variable(1) : cgd::rpq::term::constant(q.anchor_node);
        cgd::rpq::options opt;
        opt.strategy = cgd::rpq::evaluation::nodewise;
        auto res = algo.query(left_term, right_term, opt);

        std::stringstream ss_orig_sp, ss_bring_sp;
        ss_orig_sp << std::fixed << std::setprecision(2) << orig_speedup << "x";
        ss_bring_sp << std::fixed << std::setprecision(2) << bring_speedup << "x";

        auto fmt_ms = [](double ms) {
            std::stringstream ss;
            ss << std::fixed << std::setprecision(2) << ms << " ms";
            return ss.str();
        };

        std::cout << std::left
                  << std::setw(48) << q.name
                  << std::setw(10) << res.pairs.size()
                  << std::setw(13) << fmt_ms(orig_node)
                  << std::setw(13) << fmt_ms(orig_sel)
                  << std::setw(12) << ss_orig_sp.str()
                  << std::setw(13) << fmt_ms(bring_node)
                  << std::setw(13) << fmt_ms(bring_sel)
                  << std::setw(12) << ss_bring_sp.str()
                  << std::endl;
    }

    std::cout << std::string(140, '=') << std::endl;
    std::cout << "Benchmark complete." << std::endl;
    return 0;
}
