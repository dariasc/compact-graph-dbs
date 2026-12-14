#include <catch2/catch_test_macros.hpp>

#include <cgd/ltj/algorithm.hpp>
#include <cgd/ltj/results/collector.hpp>
#include <cgd/ltj/triple_pattern.hpp>
#include <cgd/ltj/veo/adaptive.hpp>
#include <cgd/ring/index.hpp>
#include <cgd/ring/query/iterator.hpp>
#include <cgd/ring/query/traits.hpp>
#include <cgd/ring/query/unidirectional_iterator.hpp>
#include <cgd/ring/query/wavelet_intersect.hpp>
#include <cgd/ring/storage/byte_bwt.hpp>
#include <cgd/ring/unidirectional_index.hpp>

#include <algorithm>
#include <cstdint>
#include <map>
#include <random>
#include <set>
#include <vector>

namespace {

// Construct a byte sequence that exercises all CompressedByteRank block modes:
// CONST, TOP1, TOP3, TOP7, SOARLE, RAW, plus multi-superblock (> 65536 bytes).
std::vector<uint8_t> make_mixed_mode_bytes() {
    constexpr size_t B = 2048;
    std::vector<uint8_t> out;
    out.reserve(B * 36 + 333);
    std::mt19937 rng(42);

    for (size_t blk = 0; blk < 36; ++blk) {
        const size_t mode = blk % 6;
        if (mode == 0) {
            // MODE_CONST
            uint8_t v = static_cast<uint8_t>((blk * 13) % 200);
            out.insert(out.end(), B, v);
        } else if (mode == 1) {
            // MODE_TOP1 with sparse exceptions
            for (size_t i = 0; i < B; ++i) {
                out.push_back((i % 29 == 0) ? static_cast<uint8_t>(50 + (i % 17)) : uint8_t(7));
            }
        } else if (mode == 2) {
            // MODE_TOP3
            uint8_t pal[3] = {3, 19, 41};
            for (size_t i = 0; i < B; ++i) {
                out.push_back((i % 43 == 0) ? static_cast<uint8_t>(100 + (i % 20)) : pal[i % 3]);
            }
        } else if (mode == 3) {
            // MODE_TOP7
            uint8_t pal[7] = {1, 2, 4, 8, 16, 32, 64};
            for (size_t i = 0; i < B; ++i) {
                out.push_back((i % 53 == 0) ? static_cast<uint8_t>(150 + (i % 30)) : pal[i % 7]);
            }
        } else if (mode == 4) {
            // MODE_SOARLE (long runs)
            for (size_t i = 0; i < B; ++i) {
                out.push_back(static_cast<uint8_t>((i / 64) * 5 + 2));
            }
        } else {
            // MODE_RAW (high entropy)
            for (size_t i = 0; i < B; ++i) {
                out.push_back(static_cast<uint8_t>(rng() % 200));
            }
        }
    }
    // Partial trailing block
    for (size_t i = 0; i < 333; ++i) {
        out.push_back(static_cast<uint8_t>(rng() % 200));
    }
    return out;
}

template <class RankIndex>
void verify_rank_primitives(const std::vector<uint8_t>& raw) {
    RankIndex idx;
    idx.build(raw);

    std::mt19937 rng(12345);
    const size_t n = raw.size();

    // Test ranges: tiny, single-block, cross-block, multi-block, multi-superblock
    std::vector<std::pair<size_t, size_t>> ranges = {
        {0, 0}, {0, 15}, {10, 55}, {2040, 2060}, {0, 2047}, {100, 4500},
        {2048, 8191}, {500, 66000}, {0, n - 1}, {n - 50, n - 1}, {n - 1, n - 1}
    };
    for (int t = 0; t < 40; ++t) {
        size_t a = rng() % n;
        size_t b = rng() % n;
        if (a > b) std::swap(a, b);
        ranges.emplace_back(a, b);
    }

    for (const auto& [l, r] : ranges) {
        // Ground truth presence bitmask
        uint64_t gt_present[4] = {0, 0, 0, 0};
        for (size_t i = l; i <= r; ++i) {
            uint8_t v = raw[i];
            gt_present[v >> 6] |= 1ULL << (v & 63);
        }

        // 1. exists_in_range
        for (uint32_t c : {0U, 1U, 2U, 7U, 19U, 50U, 100U, 199U, 200U, 255U}) {
            bool expected = ((gt_present[c >> 6] >> (c & 63)) & 1ULL) != 0;
            REQUIRE(idx.exists_in_range(l, r, static_cast<uint8_t>(c)) == expected);
        }

        // 2. collect_present_first
        alignas(32) uint64_t p_first[4] = {};
        idx.collect_present_first(l, r, p_first);
        for (int w = 0; w < 4; ++w) {
            REQUIRE(p_first[w] == gt_present[w]);
        }

        // 3. intersect_present_bytes with sparse (<=4), medium, and full masks
        std::vector<std::array<uint64_t, 4>> test_masks = {
            {~0ULL, ~0ULL, ~0ULL, ~0ULL},
            {(1ULL << 7) | (1ULL << 19), 0ULL, 1ULL << 22, 0ULL}, // pop=3
            {1ULL << 7, 0ULL, 0ULL, 0ULL},                        // pop=1
            {0ULL, 0ULL, 0ULL, 1ULL << 60},                       // absent byte >= sigma
            {0x0F0F0F0F0F0F0F0FULL, 0xAAAA5555AAAA5555ULL, 0ULL, 0ULL}
        };
        for (auto m : test_masks) {
            alignas(32) uint64_t common[4] = {m[0], m[1], m[2], m[3]};
            bool non_empty = idx.intersect_present_bytes(l, r, common);
            uint64_t exp[4] = {m[0] & gt_present[0], m[1] & gt_present[1],
                               m[2] & gt_present[2], m[3] & gt_present[3]};
            bool exp_non_empty = (exp[0] | exp[1] | exp[2] | exp[3]) != 0;
            REQUIRE(non_empty == exp_non_empty);
            for (int w = 0; w < 4; ++w) {
                REQUIRE(common[w] == exp[w]);
            }
        }

        // 4. rank_pair_multi for m = 1, 2, 3, 4, 7, 12
        const uint8_t test_syms[12] = {0, 1, 2, 3, 7, 19, 41, 50, 64, 100, 199, 250};
        for (int m : {1, 2, 3, 4, 7, 12}) {
            uint32_t out_l[16], out_r[16];
            idx.rank_pair_multi(l, r + 1, test_syms, m, out_l, out_r);
            for (int t = 0; t < m; ++t) {
                auto [el, er] = idx.rank_pair(test_syms[t], l, r + 1);
                REQUIRE(out_l[t] == el);
                REQUIRE(out_r[t] == er);
            }
        }

        // 5. rank_pair_all
        alignas(32) uint32_t all_l[256], all_r[256];
        idx.rank_pair_all(l, r + 1, all_l, all_r);
        for (int t = 0; t < 12; ++t) {
            uint8_t c = test_syms[t];
            auto [el, er] = idx.rank_pair(c, l, r + 1);
            REQUIRE(all_l[c] == el);
            REQUIRE(all_r[c] == er);
        }
    }
}

template <class WM>
void verify_wm_intersect() {
    std::mt19937 rng(777);
    const size_t n = 12000;
    std::vector<uint64_t> data_a(n), data_b(n);
    for (size_t i = 0; i < n; ++i) {
        data_a[i] = (rng() % 2000) + 1;
        data_b[i] = (rng() % 2000) + 1;
    }
    // Force same max_val -> same k_byte = 3
    data_a[0] = 100000;
    data_b[0] = 100000;

    WM wm_a(data_a);
    WM wm_b(data_b);
    REQUIRE(wm_a.k_byte == wm_b.k_byte);

    cgd::ring::wavelet_intersect_workspace ws;

    auto brute_intersect = [](const std::vector<std::pair<const std::vector<uint64_t>*, std::pair<uint64_t, uint64_t>>>& specs) {
        std::set<uint64_t> acc;
        for (uint64_t i = specs[0].second.first; i <= specs[0].second.second; ++i) {
            acc.insert((*specs[0].first)[i]);
        }
        for (size_t s = 1; s < specs.size(); ++s) {
            std::set<uint64_t> cur;
            for (uint64_t i = specs[s].second.first; i <= specs[s].second.second; ++i) {
                uint64_t v = (*specs[s].first)[i];
                if (acc.count(v)) cur.insert(v);
            }
            acc = std::move(cur);
        }
        return std::vector<uint64_t>(acc.begin(), acc.end());
    };

    // Test heterogeneous 2-way, 3-way, 4-way intersections + early stop
    for (int trial = 0; trial < 30; ++trial) {
        size_t k = 2 + (trial % 4);
        const WM* wms[8];
        uint64_t L[8], R[8];
        std::vector<std::pair<const std::vector<uint64_t>*, std::pair<uint64_t, uint64_t>>> specs;

        for (size_t i = 0; i < k; ++i) {
            bool use_b = ((trial + i) & 1U) != 0;
            wms[i] = use_b ? &wm_b : &wm_a;
            uint64_t a = rng() % n;
            uint64_t b = rng() % n;
            if (a > b) std::swap(a, b);
            if (trial % 5 == 0 && i == 0) b = a; // singleton test
            L[i] = a;
            R[i] = b;
            specs.push_back({use_b ? &data_b : &data_a, {a, b}});
        }

        auto expected = brute_intersect(specs);
        std::vector<uint64_t> got;
        bool completed = cgd::ring::for_each_wavelet_intersect(wms, L, R, k, ws, [&](uint64_t v) {
            got.push_back(v);
            return true;
        });
        REQUIRE(completed);
        REQUIRE(got == expected);

        // Verify for_each_wavelet_intersect_with_ranks matches backward_step on every interval
        std::vector<uint64_t> got_wr;
        bool completed_wr = cgd::ring::for_each_wavelet_intersect_with_ranks(
            wms, L, R, k, ws, [&](uint64_t v, const uint64_t* rl, const uint64_t* rr) {
                got_wr.push_back(v);
                for (size_t i = 0; i < k; ++i) {
                    auto [el, er] = wms[i]->backward_step(L[i], R[i], v);
                    REQUIRE(rl[i] == el);
                    REQUIRE(rr[i] == er);
                }
                return true;
            });
        REQUIRE(completed_wr);
        REQUIRE(got_wr == expected);

        // Early stop at limit = 3
        if (expected.size() > 3) {
            std::vector<uint64_t> limited;
            bool done = cgd::ring::for_each_wavelet_intersect(wms, L, R, k, ws, [&](uint64_t v) {
                limited.push_back(v);
                return limited.size() < 3;
            });
            REQUIRE(!done);
            REQUIRE(limited.size() == 3);
            REQUIRE(std::vector<uint64_t>(expected.begin(), expected.begin() + 3) == limited);
        }
    }
}

using query_t = std::vector<cgd::ltj::triple_pattern>;

cgd::ltj::triple_pattern make_tp(uint64_t s, bool sv, uint64_t p, bool pv, uint64_t o, bool ov) {
    cgd::ltj::triple_pattern tp;
    if (sv) tp.var_s(s); else tp.const_s(s);
    if (pv) tp.var_p(p); else tp.const_p(p);
    if (ov) tp.var_o(o); else tp.const_o(o);
    return tp;
}

template <class Index, class Iterator, class Trait>
std::set<std::map<uint8_t, uint64_t>> run_bgp(Index& idx, query_t& q, uint64_t limit = 0) {
    using veo_t = cgd::ltj::veo::adaptive<Iterator, Trait>;
    using algo_t = cgd::ltj::algorithm<Iterator, veo_t>;
    using res_t = cgd::ltj::results::collector<typename algo_t::tuple_type>;

    algo_t algo(&q, &idx);
    res_t res;
    algo.join(res, limit, 0);

    std::set<std::map<uint8_t, uint64_t>> out;
    for (size_t i = 0; i < res.size(); ++i) {
        std::map<uint8_t, uint64_t> row;
        for (const auto& [var, val] : res[i]) {
            row[var] = val;
        }
        out.insert(std::move(row));
    }
    return out;
}

} // namespace

TEST_CASE("BidirectionalByteRank SIMD intersection and multi-rank primitives", "[ring][wavelet-intersect]") {
    auto raw = make_mixed_mode_bytes();
    verify_rank_primitives<cgd::ring::detail::BidirectionalByteRank<2048, 65536>>(raw);
}

TEST_CASE("CompressedByteRank SIMD intersection and multi-rank primitives", "[ring][wavelet-intersect]") {
    auto raw = make_mixed_mode_bytes();
    verify_rank_primitives<cgd::ring::detail::CompressedByteRank<2048, 65536>>(raw);
}

TEST_CASE("for_each_wavelet_intersect matches brute force on byte_wm and compressed_byte_wm", "[ring][wavelet-intersect]") {
    verify_wm_intersect<cgd::ring::byte_wm<2048, cgd::ring::detail::BidirectionalByteRank>>();
    verify_wm_intersect<cgd::ring::byte_wm<2048, cgd::ring::detail::CompressedByteRank>>();
}

TEST_CASE("Differential BGP joins: b-ring, cb-ring, b-uring, cb-uring match plain ring", "[ring][wavelet-intersect][bgp]") {
    // Build a synthetic graph with rich stars, chains, cycles, and triangles
    std::vector<cgd::rdf::triple> triples;
    std::mt19937 rng(2026);
    const uint32_t num_nodes = 120;
    const uint32_t num_preds = 8;

    std::set<cgd::rdf::triple> uniq;
    // Dense star structure on predicates 1..4
    for (uint32_t s = 1; s <= 60; ++s) {
        for (uint32_t p = 1; p <= 4; ++p) {
            if ((s + p) % 2 == 0 || (rng() % 3 == 0)) {
                uniq.insert({s, p, static_cast<uint32_t>((s * 7 + p * 11) % num_nodes + 1)});
            }
        }
    }
    // Chains, cycles, and triangles
    for (uint32_t i = 0; i < 1200; ++i) {
        uint32_t s = (rng() % num_nodes) + 1;
        uint32_t p = (rng() % num_preds) + 1;
        uint32_t o = (rng() % num_nodes) + 1;
        uniq.insert({s, p, o});
    }
    triples.assign(uniq.begin(), uniq.end());

    auto t1 = triples, t2 = triples, t3 = triples, t4 = triples, t5 = triples;
    cgd::ring::plain_index ref_idx(t1);
    cgd::ring::byte_index b_idx(t2);
    cgd::ring::compressed_byte_index cb_idx(t3);
    cgd::ring::byte_unidirectional_index bu_idx(t4);
    cgd::ring::compressed_byte_unidirectional_index cbu_idx(t5);

    std::vector<query_t> queries = {
        // 2-way S-S star
        {make_tp(0, true, 1, false, 1, true), make_tp(0, true, 2, false, 2, true)},
        // 4-way S-S star
        {make_tp(0, true, 1, false, 1, true), make_tp(0, true, 2, false, 2, true),
         make_tp(0, true, 3, false, 3, true), make_tp(0, true, 4, false, 4, true)},
        // S-O chain (?x 1 ?y . ?y 2 ?z)
        {make_tp(0, true, 1, false, 1, true), make_tp(1, true, 2, false, 2, true)},
        // 2-cycle (?x 1 ?y . ?y 1 ?x)
        {make_tp(0, true, 1, false, 1, true), make_tp(1, true, 1, false, 0, true)},
        // Triangle (?x 1 ?y . ?y 2 ?z . ?x 3 ?z)
        {make_tp(0, true, 1, false, 1, true), make_tp(1, true, 2, false, 2, true),
         make_tp(0, true, 3, false, 2, true)},
        // O-O join (?x 1 ?z . ?y 2 ?z)
        {make_tp(0, true, 1, false, 2, true), make_tp(1, true, 2, false, 2, true)},
        // Constant (S, P) pattern + join (tests S->P init in unidirectional_iterator)
        {make_tp(2, false, 1, false, 0, true), make_tp(0, true, 2, false, 1, true)},
        // Mixed compatible + forward-step in b-ring: ?x 1 ?y . ?x 2 ?z . ?w 3 ?x
        {make_tp(0, true, 1, false, 1, true), make_tp(0, true, 2, false, 2, true),
         make_tp(3, true, 3, false, 0, true)},
        // Empty intersection (non-existent predicate combo with constant)
        {make_tp(0, true, 1, false, 999999, false), make_tp(0, true, 2, false, 1, true)},
        // Single-triple 2-variable patterns (tests backward-first lonely ordering & k=1 fast path)
        {make_tp(0, true, 1, false, 1, true)},   // (?s, C, ?o)
        {make_tp(2, false, 0, true, 1, true)},   // (C, ?p, ?o) -> Ring should pick ?o before ?p
        {make_tp(0, true, 1, true, 15, false)},  // (?s, ?p, C) -> Ring should pick ?p before ?s
        // Q17-like 6-triple nested multi-depth intersection (?x1, ?x3, ?x2, ?x4)
        {make_tp(0, true, 1, false, 1, true), make_tp(2, true, 1, false, 3, true),
         make_tp(0, true, 2, false, 2, true), make_tp(0, true, 3, false, 10, false),
         make_tp(2, true, 3, false, 10, false), make_tp(3, true, 4, false, 1, true)},
    };

    for (auto q : queries) {
        auto expected = run_bgp<cgd::ring::plain_index,
                                cgd::ring::iterator<cgd::ring::plain_index, uint8_t, uint64_t>,
                                cgd::ring::util::trait_size>(ref_idx, q);

        auto got_b = run_bgp<cgd::ring::byte_index,
                             cgd::ring::iterator<cgd::ring::byte_index, uint8_t, uint64_t>,
                             cgd::ring::util::trait_size>(b_idx, q);
        auto got_cb = run_bgp<cgd::ring::compressed_byte_index,
                              cgd::ring::iterator<cgd::ring::compressed_byte_index, uint8_t, uint64_t>,
                              cgd::ring::util::trait_size>(cb_idx, q);
        auto got_bu = run_bgp<cgd::ring::byte_unidirectional_index,
                              cgd::ring::unidirectional_iterator<cgd::ring::byte_unidirectional_index, uint8_t, uint64_t>,
                              cgd::ring::util::trait_size>(bu_idx, q);
        auto got_cbu = run_bgp<cgd::ring::compressed_byte_unidirectional_index,
                               cgd::ring::unidirectional_iterator<cgd::ring::compressed_byte_unidirectional_index, uint8_t, uint64_t>,
                               cgd::ring::util::trait_size>(cbu_idx, q);

        REQUIRE(got_b == expected);
        REQUIRE(got_cb == expected);
        REQUIRE(got_bu == expected);
        REQUIRE(got_cbu == expected);

        // Also test LIMIT = 5 early termination
        if (expected.size() > 5) {
            auto lim_b = run_bgp<cgd::ring::byte_index,
                                 cgd::ring::iterator<cgd::ring::byte_index, uint8_t, uint64_t>,
                                 cgd::ring::util::trait_size>(b_idx, q, 5);
            auto lim_bu = run_bgp<cgd::ring::byte_unidirectional_index,
                                  cgd::ring::unidirectional_iterator<cgd::ring::byte_unidirectional_index, uint8_t, uint64_t>,
                                  cgd::ring::util::trait_size>(bu_idx, q, 5);
            REQUIRE(lim_b.size() == 5);
            REQUIRE(lim_bu.size() == 5);
            for (const auto& row : lim_b) REQUIRE(expected.count(row) == 1);
            for (const auto& row : lim_bu) REQUIRE(expected.count(row) == 1);
        }
    }
}
