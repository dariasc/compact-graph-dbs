#include <algorithm>
#include <chrono>
#include <cstdint>
#include <iomanip>
#include <iostream>
#include <memory>
#include <numeric>
#include <string>
#include <vector>

#include <cgd/cltj/index/compact.hpp>
#include <cgd/cltj/query/iterator.hpp>
#include <cgd/crpq.hpp>
#include <cgd/crpq/detail/triple_cursor.hpp>
#include <cgd/rpq.hpp>
#include <absl/container/flat_hash_set.h>

namespace {

using index_type = cgd::cltj::index;
using iterator_type = cgd::cltj::iterator<index_type, uint8_t, uint64_t>;
using algorithm_type = cgd::crpq::algorithm<index_type, iterator_type>;
using triple_cursor_type = cgd::crpq::detail::triple_cursor<iterator_type>;
using tuple_type = algorithm_type::tuple_type;

struct count_sink {
    uint64_t count = 0;

    void add(const tuple_type&) {
        ++count;
    }

    void add_pair(uint64_t, uint64_t) {
        ++count;
    }

    uint64_t size() const {
        return count;
    }
};

cgd::ltj::term_pattern variable(uint64_t id) {
    return {id, true};
}

cgd::ltj::term_pattern constant(uint64_t id) {
    return {id, false};
}

cgd::ltj::triple_pattern triple(cgd::ltj::term_pattern subject, uint64_t predicate, cgd::ltj::term_pattern object) {
    return {subject, constant(predicate), object};
}

enum class MatchDistribution { Early, Uniform, Late, Disjoint };

struct BenchmarkDataset {
    std::vector<cgd::rdf::triple> triples;
    uint64_t anchor = 1;
    uint64_t path_predicate = 1;
    uint64_t triple_predicate = 2;
    std::vector<uint64_t> bfs_reachable;
};

BenchmarkDataset generate_dataset(MatchDistribution dist, size_t target_reachable = 5000, size_t num_triples = 50000) {
    BenchmarkDataset dataset;
    dataset.anchor = 1;
    dataset.path_predicate = 1;
    dataset.triple_predicate = 2;

    // 1. Build a DAG/Tree rooted at anchor (1) with branching factor 4
    std::vector<uint64_t> frontier = {dataset.anchor};
    dataset.bfs_reachable.push_back(dataset.anchor);

    uint64_t next_id = 2;
    size_t front_idx = 0;
    while (front_idx < dataset.bfs_reachable.size() && dataset.bfs_reachable.size() < target_reachable) {
        uint64_t parent = dataset.bfs_reachable[front_idx++];
        for (int b = 0; b < 4 && dataset.bfs_reachable.size() < target_reachable; ++b) {
            uint64_t child = next_id++;
            dataset.triples.push_back({{parent, dataset.path_predicate, child}});
            dataset.bfs_reachable.push_back(child);
        }
    }

    // 2. Build Triples for predicate 2 (?x :P2 ?y)
    // Non-reachable node id pool
    uint64_t outside_pool_start = 1000000;
    std::vector<uint64_t> matching_subjects;

    if (dist == MatchDistribution::Early) {
        // First 500 reachable nodes match
        size_t count = std::min<size_t>(500, dataset.bfs_reachable.size());
        for (size_t i = 1; i < count; ++i) { // skip anchor if desired, or include
            matching_subjects.push_back(dataset.bfs_reachable[i]);
        }
    } else if (dist == MatchDistribution::Uniform) {
        // Every 25th node matches (approx 200 matches)
        for (size_t i = 1; i < dataset.bfs_reachable.size(); i += 25) {
            matching_subjects.push_back(dataset.bfs_reachable[i]);
        }
    } else if (dist == MatchDistribution::Late) {
        // Last 200 nodes match
        size_t start = dataset.bfs_reachable.size() > 200 ? dataset.bfs_reachable.size() - 200 : 0;
        for (size_t i = start; i < dataset.bfs_reachable.size(); ++i) {
            matching_subjects.push_back(dataset.bfs_reachable[i]);
        }
    } else if (dist == MatchDistribution::Disjoint) {
        // 0 matches
    }

    // Add matching triples
    for (uint64_t s : matching_subjects) {
        dataset.triples.push_back({{s, dataset.triple_predicate, s * 10}});
    }

    // Fill remaining triples up to num_triples using outside nodes
    size_t remaining = num_triples > matching_subjects.size() ? num_triples - matching_subjects.size() : 0;
    for (size_t i = 0; i < remaining; ++i) {
        uint64_t s = outside_pool_start + i;
        dataset.triples.push_back({{s, dataset.triple_predicate, s * 10}});
    }

    std::sort(dataset.triples.begin(), dataset.triples.end(), [](const auto& a, const auto& b) {
        if (a[0] != b[0])
            return a[0] < b[0];
        if (a[1] != b[1])
            return a[1] < b[1];
        return a[2] < b[2];
    });

    return dataset;
}

// 1. Passive Filter (Triple Produces, Path Filters)
uint64_t run_passive_filter(index_type& index, const cgd::crpq::query& query, uint64_t limit) {
    algorithm_type alg(query, index, {{"<p>", 1}});
    alg.set_materialization_budget(0); // Force triple as producer
    count_sink sink;
    alg.join(sink, limit);
    return sink.size();
}

// 2. Upfront Full Materialization (Budgeted Leapfrog Triejoin)
uint64_t run_upfront_materialization(index_type& index, const cgd::crpq::query& query, uint64_t limit,
                                     uint64_t budget = 100000) {
    algorithm_type alg(query, index, {{"<p>", 1}});
    alg.set_materialization_budget(budget);
    count_sink sink;
    alg.join(sink, limit);
    return sink.size();
}

// 3. Incremental Streaming (Lazy 1-by-1 INLJ)
uint64_t run_incremental_stream(index_type& index, const cgd::rpq::automaton& automaton, uint64_t anchor,
                                uint64_t predicate_triple, uint64_t limit) {
    cgd::query::execution_context context;
    cgd::rpq::session<index_type> session(index, automaton, cgd::rpq::direction::forward, anchor,
                                          cgd::rpq::evaluation::nodewise);

    cgd::ltj::triple_pattern pattern{variable(0), constant(predicate_triple), variable(1)};
    triple_cursor_type tc(pattern, index);

    count_sink sink;
    while (auto x = session.next(context)) {
        if (tc.supports(0, x, context)) {
            tc.down(0, x);
            auto objects = tc.seek_all(1);
            for (auto y : objects) {
                sink.add_pair(x, y);
                if (limit > 0 && sink.size() >= limit) {
                    tc.up(0);
                    return sink.size();
                }
            }
            tc.up(0);
        }
    }
    return sink.size();
}

// 4. Chunked Micro-batching (Batches of C)
uint64_t run_chunked_batch(index_type& index, const cgd::rpq::automaton& automaton, uint64_t anchor,
                           uint64_t predicate_triple, size_t chunk_size, uint64_t limit) {
    cgd::query::execution_context context;
    cgd::rpq::session<index_type> session(index, automaton, cgd::rpq::direction::forward, anchor,
                                          cgd::rpq::evaluation::nodewise);

    cgd::ltj::triple_pattern pattern{variable(0), constant(predicate_triple), variable(1)};
    triple_cursor_type tc(pattern, index);

    count_sink sink;
    std::vector<uint64_t> chunk;
    chunk.reserve(chunk_size);

    while (!session.complete()) {
        chunk.clear();
        while (chunk.size() < chunk_size) {
            auto node = session.next(context);
            if (node == 0)
                break;
            chunk.push_back(node);
        }
        if (chunk.empty())
            break;

        std::sort(chunk.begin(), chunk.end());
        chunk.erase(std::unique(chunk.begin(), chunk.end()), chunk.end());

        size_t idx = 0;
        uint64_t candidate = chunk[idx];
        while (idx < chunk.size() && candidate != 0) {
            uint64_t next_triple = tc.leap(0, candidate);
            if (next_triple == 0)
                break;
            if (next_triple == candidate) {
                tc.down(0, candidate);
                auto objs = tc.seek_all(1);
                for (auto o : objs) {
                    sink.add_pair(candidate, o);
                    if (limit > 0 && sink.size() >= limit) {
                        tc.up(0);
                        tc.leap_done();
                        return sink.size();
                    }
                }
                tc.up(0);
                ++idx;
                if (idx >= chunk.size())
                    break;
                candidate = chunk[idx];
            } else {
                auto it = std::lower_bound(chunk.begin() + idx, chunk.end(), next_triple);
                if (it == chunk.end())
                    break;
                idx = std::distance(chunk.begin(), it);
                candidate = *it;
            }
        }
        tc.leap_done();
    }
    return sink.size();
}

// 5. Interleaved Dual Producer / Filter (Symmetric / Cooperative with Deduplication)
uint64_t run_interleaved_cooperative(index_type& index, const cgd::rpq::automaton& automaton, uint64_t anchor,
                                     uint64_t predicate_triple, uint64_t limit) {
    cgd::query::execution_context context;
    cgd::rpq::session<index_type> session(index, automaton, cgd::rpq::direction::forward, anchor,
                                          cgd::rpq::evaluation::nodewise);

    cgd::ltj::triple_pattern pattern{variable(0), constant(predicate_triple), variable(1)};
    triple_cursor_type tc_filter(pattern, index);
    triple_cursor_type tc_prod(pattern, index);

    count_sink sink;
    absl::flat_hash_set<uint64_t> bound;

    bool triple_first = true;
    uint64_t triple_prev = 0;
    bool triple_done = false;
    bool path_done = false;

    while (!triple_done && !path_done) {
        // Turn 1: Triple produces candidate, Path filters
        uint64_t t_cand = tc_prod.next_candidate(0, triple_first, triple_prev, context);
        triple_first = false;
        if (t_cand == 0) {
            triple_done = true;
            break;
        }
        triple_prev = t_cand;

        if (bound.find(t_cand) == bound.end()) {
            if (session.contains(t_cand, context)) {
                bound.insert(t_cand);
                tc_prod.down(0, t_cand);
                auto objs = tc_prod.seek_all(1);
                for (auto o : objs) {
                    sink.add_pair(t_cand, o);
                    if (limit > 0 && sink.size() >= limit) {
                        tc_prod.up(0);
                        tc_prod.candidate_done(0);
                        return sink.size();
                    }
                }
                tc_prod.up(0);
            }
        }

        // Turn 2: Path produces candidate, Triple filters
        uint64_t p_cand = session.next(context);
        if (p_cand == 0) {
            path_done = true;
            break;
        }

        if (bound.find(p_cand) == bound.end()) {
            if (tc_filter.supports(0, p_cand, context)) {
                bound.insert(p_cand);
                tc_filter.down(0, p_cand);
                auto objs = tc_filter.seek_all(1);
                for (auto o : objs) {
                    sink.add_pair(p_cand, o);
                    if (limit > 0 && sink.size() >= limit) {
                        tc_filter.up(0);
                        tc_prod.candidate_done(0);
                        return sink.size();
                    }
                }
                tc_filter.up(0);
            }
        }
    }
    tc_prod.candidate_done(0);
    return sink.size();
}

// 6. Optimistic Path Streaming with Dynamic Bailout
uint64_t run_optimistic_bailout(index_type& index, const cgd::rpq::automaton& automaton, uint64_t anchor,
                                uint64_t predicate_triple, uint64_t limit) {
    cgd::query::execution_context context;
    cgd::rpq::session<index_type> session(index, automaton, cgd::rpq::direction::forward, anchor,
                                          cgd::rpq::evaluation::nodewise);

    cgd::ltj::triple_pattern pattern{variable(0), constant(predicate_triple), variable(1)};
    triple_cursor_type tc_filter(pattern, index);
    triple_cursor_type tc_prod(pattern, index);

    count_sink sink;

    // Dynamic budget: directly derived from the competitor relation's index cardinality
    uint64_t N_triple = tc_prod.producer_cost(0);
    uint64_t budget = std::min<uint64_t>(N_triple, 500);

    std::vector<uint64_t> emitted_in_phase1;
    uint64_t consecutive_misses = 0;
    bool bailed_out = false;

    // === PHASE 1: Optimistic Path Producer ===
    while (auto p = session.next(context)) {
        if (tc_filter.supports(0, p, context)) {
            consecutive_misses = 0;
            emitted_in_phase1.push_back(p);
            tc_filter.down(0, p);
            auto objs = tc_filter.seek_all(1);
            for (auto o : objs) {
                sink.add_pair(p, o);
                if (limit > 0 && sink.size() >= limit) {
                    tc_filter.up(0);
                    return sink.size();
                }
            }
            tc_filter.up(0);
        } else {
            ++consecutive_misses;
            if (consecutive_misses >= budget) {
                bailed_out = true;
                break;
            }
        }
    }

    if (!bailed_out) {
        return sink.size();
    }

    // === PHASE 2 & 3: Triple Producer Fallback ===
    std::sort(emitted_in_phase1.begin(), emitted_in_phase1.end());

    bool first = true;
    uint64_t prev = 0;
    while (auto t = tc_prod.next_candidate(0, first, prev, context)) {
        first = false;
        prev = t;

        // Skip if already handled in Phase 1
        if (std::binary_search(emitted_in_phase1.begin(), emitted_in_phase1.end(), t)) {
            continue;
        }

        // Test reachability (session preserves visited states in m_seen!)
        if (session.contains(t, context)) {
            tc_prod.down(0, t);
            auto objs = tc_prod.seek_all(1);
            for (auto o : objs) {
                sink.add_pair(t, o);
                if (limit > 0 && sink.size() >= limit) {
                    tc_prod.up(0);
                    tc_prod.candidate_done(0);
                    return sink.size();
                }
            }
            tc_prod.up(0);
        }
    }
    tc_prod.candidate_done(0);
    return sink.size();
}

template <class Func> double time_execution_us(Func&& f, size_t iters = 5) {
    // Warmup
    f();
    auto start = std::chrono::high_resolution_clock::now();
    for (size_t i = 0; i < iters; ++i) {
        f();
    }
    auto end = std::chrono::high_resolution_clock::now();
    return std::chrono::duration_cast<std::chrono::nanoseconds>(end - start).count() / (1000.0 * iters);
}

void benchmark_scenario(const std::string& name, MatchDistribution dist, size_t K, size_t N) {
    std::cout << "\n=======================================================\n";
    std::cout << "Scenario: " << name << " (Path K=" << K << ", Triples N=" << N << ")\n";
    std::cout << "=======================================================\n";

    auto dataset = generate_dataset(dist, K, N);
    index_type index(dataset.triples);

    cgd::crpq::query query{cgd::crpq::path_pattern{constant(dataset.anchor), "(<p>)+", variable(0)},
                           triple(variable(0), dataset.triple_predicate, variable(1))};
    cgd::rpq::automaton automaton("(<p>)+", {{"<p>", 1}});

    std::vector<uint64_t> limits = {1, 10, 100, 0}; // 0 = ALL

    std::cout << std::left << std::setw(10) << "Limit" << std::setw(16) << "Passive Filter" << std::setw(16)
              << "Incr Stream" << std::setw(16) << "Chunked (64)" << std::setw(16)
              << "Interleaved" << std::setw(16) << "Optimistic" << std::setw(12) << "Results"
              << "\n";
    std::cout << std::string(102, '-') << "\n";

    for (uint64_t lim : limits) {
        std::string lim_str = (lim == 0 ? "ALL" : std::to_string(lim));

        uint64_t res_count = 0;
        double t_passive = time_execution_us([&]() { res_count = run_passive_filter(index, query, lim); },
                                             (lim == 0 || dist == MatchDistribution::Disjoint ? 2 : 5));

        double t_incr = time_execution_us(
            [&]() {
                res_count = run_incremental_stream(index, automaton, dataset.anchor, dataset.triple_predicate, lim);
            },
            5);

        double t_chunk64 = time_execution_us(
            [&]() {
                res_count = run_chunked_batch(index, automaton, dataset.anchor, dataset.triple_predicate, 64, lim);
            },
            5);

        double t_interleaved = time_execution_us(
            [&]() {
                res_count = run_interleaved_cooperative(index, automaton, dataset.anchor, dataset.triple_predicate, lim);
            },
            5);

        double t_optimistic = time_execution_us(
            [&]() {
                res_count = run_optimistic_bailout(index, automaton, dataset.anchor, dataset.triple_predicate, lim);
            },
            5);

        auto fmt_time = [](double us) {
            std::stringstream ss;
            if (us >= 1000.0) {
                ss << std::fixed << std::setprecision(2) << (us / 1000.0) << " ms";
            } else {
                ss << std::fixed << std::setprecision(1) << us << " us";
            }
            return ss.str();
        };

        std::cout << std::left << std::setw(10) << lim_str << std::setw(16) << fmt_time(t_passive) << std::setw(16)
                  << fmt_time(t_incr) << std::setw(16) << fmt_time(t_chunk64)
                  << std::setw(16) << fmt_time(t_interleaved) << std::setw(16) << fmt_time(t_optimistic) << std::setw(12) << res_count << "\n";
    }
}

} // namespace

int main() {
    std::cout << "SYNTHETIC BENCHMARK: Path Producer Inversion & Materialization Strategies\n";
    std::cout << "Testing: Passive Filter vs Upfront Materialization vs Incremental vs Chunking vs Interleaved\n";

    // 1. Medium Path (K=5000, N=50000)
    benchmark_scenario("1. Early Match (K=5000, N=50k)", MatchDistribution::Early, 5000, 50000);
    benchmark_scenario("2. Uniform Sparse Match (K=5000, N=50k)", MatchDistribution::Uniform, 5000, 50000);
    benchmark_scenario("3. Late Match (K=5000, N=50k)", MatchDistribution::Late, 5000, 50000);
    benchmark_scenario("4. Zero Matches (K=5000, N=50k)", MatchDistribution::Disjoint, 5000, 50000);

    // 2. Large Path (K=20000, N=100000)
    benchmark_scenario("5. Early Match Large (K=20000, N=100k)", MatchDistribution::Early, 20000, 100000);
    benchmark_scenario("6. Uniform Match Large (K=20000, N=100k)", MatchDistribution::Uniform, 20000, 100000);

    // 3. Extreme Asymmetries (Testing where Interleaved / Dual Producer might shine or hurt)
    benchmark_scenario("7. Tiny Path vs Huge Triple (K=20, N=50k)", MatchDistribution::Early, 20, 50000);
    benchmark_scenario("8. Huge Path vs Tiny Triple (K=5000, N=20)", MatchDistribution::Early, 5000, 20);

    return 0;
}
