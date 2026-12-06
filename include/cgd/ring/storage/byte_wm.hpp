/*
 * byte_wm.hpp
 *
 * Pure Byte-at-a-Time (Radix-256) Wavelet Matrix conforming to the SDSL
 * Wavelet Matrix interface used by The Ring index.
 * All levels are 256-ary byte arrays scanned via AVX2 vectorization.
 * The bitwidth is always rounded up to the nearest multiple of 8 (zero binary levels).
 */

#ifndef CGD_RING_STORAGE_BYTE_WM_HPP
#define CGD_RING_STORAGE_BYTE_WM_HPP

#include <cgd/ring/storage/byte_level.hpp>

#include <sdsl/structure_tree.hpp>
#include <sdsl/vectors.hpp>

#include <algorithm>
#include <array>
#include <cassert>
#include <cstdint>
#include <cstring>
#include <immintrin.h>
#include <iostream>
#include <numeric>
#include <type_traits>
#include <utility>
#include <vector>

#if (defined(__GNUC__) || defined(__clang__)) && !defined(CGD_NO_AVX2)
#pragma GCC target("avx2,bmi2")
#endif

namespace cgd::ring {

template <size_t B_SIZE = 2048,
          template <size_t, size_t> class ByteRank = detail::BidirectionalByteRank>
class byte_wm {
public:
    static constexpr bool is_multiary = true;
    typedef uint64_t value_type;
    typedef uint64_t size_type;

    struct node_type {
        size_type offset = 0;
        size_type size = 0;
        size_type level = 0;
        value_type prefix = 0;
    };

    struct ByteLevel {
        ByteRank<B_SIZE, 65536> index;
        std::vector<uint64_t> C; // Prefix counts (257 entries)
    };

    size_type n = 0;
    int w = 8;
    int k_byte = 1;
    size_type total_levels = 1;
    size_type max_level = 1;
    value_type max_val = 0;

    std::vector<ByteLevel> byte_levels;

    byte_wm() = default;

    template <class Container>
    explicit byte_wm(const Container& input) {
        build(input);
    }

    template <class Container>
    void build(const Container& input) {
        n = input.size();
        if (n == 0) {
            w = 8;
            k_byte = 1;
            total_levels = max_level = 1;
            max_val = 0;
            byte_levels.resize(1);
            byte_levels[0].C.assign(257, 0);
            return;
        }

        max_val = 0;
        for (size_t i = 0; i < n; ++i) {
            if (static_cast<uint64_t>(input[i]) > max_val) {
                max_val = input[i];
            }
        }

        uint8_t raw_w = (max_val == 0) ? 1 : (64 - __builtin_clzll(max_val));
        k_byte = (raw_w + 7) / 8;
        w = k_byte * 8;
        total_levels = max_level = k_byte;

        byte_levels.resize(k_byte);

        std::vector<uint64_t> arr(n);
        for (size_t i = 0; i < n; ++i) arr[i] = input[i];

        for (int l = 0; l < k_byte; ++l) {
            int shift = (k_byte - 1 - l) * 8;
            std::vector<uint8_t> lvl_data(n);
            byte_levels[l].C.assign(257, 0);

            for (size_t i = 0; i < n; ++i) {
                uint8_t byte = (arr[i] >> shift) & 0xFF;
                lvl_data[i] = byte;
                byte_levels[l].C[byte + 1]++;
            }
            for (int c = 1; c <= 256; ++c) byte_levels[l].C[c] += byte_levels[l].C[c - 1];

            byte_levels[l].index.build(lvl_data);

            std::vector<uint64_t> next_arr(n);
            std::vector<uint64_t> write_pos = byte_levels[l].C;
            for (size_t i = 0; i < n; ++i) {
                uint8_t byte = lvl_data[i];
                next_arr[write_pos[byte]++] = arr[i];
            }
            arr = std::move(next_arr);
        }
    }

    inline size_type size() const { return n; }
    inline bool empty() const { return n == 0; }

    inline size_type start_pos(value_type val) const {
        size_type idx = 0;
        for (int l = 0; l < k_byte; ++l) {
            uint8_t byte = (val >> ((k_byte - 1 - l) * 8)) & 0xFF;
            uint64_t base_c = byte_levels[l].C[byte];
            const auto* next_idx = (l + 1 < k_byte) ? &byte_levels[l + 1].index : nullptr;
            uint8_t next_b = (l + 1 < k_byte) ? ((val >> ((k_byte - 2 - l) * 8)) & 0xFF) : 0;
            idx = base_c + (idx == 0 ? 0 : byte_levels[l].index.rank_prefetch_next(byte, idx, next_idx, next_b, base_c));
        }
        return idx;
    }

    // Access operator[]: symbol at 0-indexed position idx
    inline value_type operator[](size_type idx) const {
        assert(idx < n);
        value_type val = 0;
        for (int l = 0; l < k_byte; ++l) {
            uint8_t byte = byte_levels[l].index.access(idx);
            val = (val << 8) | byte;
            if (l + 1 < k_byte) {
                idx = byte_levels[l].C[byte] + byte_levels[l].index.rank(byte, idx);
            }
        }
        return val;
    }

    // Rank of symbol val in [0..pos-1]
    inline size_type rank(size_type pos, value_type val) const {
        if (__builtin_expect(pos == 0 || val > max_val, 0)) return 0;
        if (__builtin_expect(pos > n, 0)) pos = n;

        size_type idx = pos;
        size_type start = 0;

        for (int l = 0; l < k_byte; ++l) {
            uint8_t byte = (val >> ((k_byte - 1 - l) * 8)) & 0xFF;
            uint64_t base_c = byte_levels[l].C[byte];
            const auto* next_idx = (l + 1 < k_byte) ? &byte_levels[l + 1].index : nullptr;
            uint8_t next_b = (l + 1 < k_byte) ? ((val >> ((k_byte - 2 - l) * 8)) & 0xFF) : 0;
            auto [rs, ri] = byte_levels[l].index.rank_pair_prefetch_next(byte, start, idx, next_idx, next_b, base_c);
            start = base_c + rs;
            idx = base_c + ri;
            if (idx == start) return 0;
        }

        return (idx >= start) ? (idx - start) : 0;
    }

    // Select: 1-indexed occurrence k of val
    inline size_type select(size_type k_1indexed, value_type val) const {
        if (__builtin_expect(k_1indexed == 0 || val > max_val, 0)) return n;
        size_type k_occ = k_1indexed - 1;

        size_type start = 0;
        size_type end = n;

        for (int l = 0; l < k_byte; ++l) {
            uint8_t byte = (val >> ((k_byte - 1 - l) * 8)) & 0xFF;
            uint64_t base_c = byte_levels[l].C[byte];
            const auto* next_idx = (l + 1 < k_byte) ? &byte_levels[l + 1].index : nullptr;
            uint8_t next_b = (l + 1 < k_byte) ? ((val >> ((k_byte - 2 - l) * 8)) & 0xFF) : 0;
            auto [rs, re] = byte_levels[l].index.rank_pair_prefetch_next(byte, start, end, next_idx, next_b, base_c);
            start = base_c + rs;
            end = base_c + re;
        }

        size_type count = (end >= start) ? (end - start) : 0;
        if (k_occ >= count) return n;

        size_type idx = start + k_occ;

        for (int l = k_byte - 1; l >= 0; --l) {
            uint8_t byte = (val >> ((k_byte - 1 - l) * 8)) & 0xFF;
            idx = byte_levels[l].index.select(byte, idx - byte_levels[l].C[byte]);
        }
        return idx;
    }

    // Inverse select: returns {rank(pos, c), c} where c = (*this)[pos] in a single downward pass
    inline std::pair<size_type, value_type> inverse_select(size_type pos) const {
        assert(pos < n);
        value_type val = 0;
        size_type cur_pos = pos;
        size_type start = 0;

        for (int l = 0; l < k_byte; ++l) {
            uint8_t byte = byte_levels[l].index.access(cur_pos);
            val = (val << 8) | byte;
            uint64_t base_c = byte_levels[l].C[byte];
            auto [rs, rp] = byte_levels[l].index.rank_pair(byte, start, cur_pos);
            start = base_c + rs;
            cur_pos = base_c + rp;
        }

        size_type rnk = (cur_pos >= start) ? (cur_pos - start) : 0;
        return {rnk, val};
    }

    // select_next: finds occurrence r+1 of symbol c after position i
    inline std::pair<size_type, size_type> select_next(size_type i, value_type c, size_type n_elems) const {
        if (i > n || c > max_val) return {0, 0};
        size_type idx = i;
        size_type start = 0;

        for (int l = 0; l < k_byte; ++l) {
            uint8_t byte = (c >> ((k_byte - 1 - l) * 8)) & 0xFF;
            uint64_t base_c = byte_levels[l].C[byte];
            start = base_c + (start == 0 ? 0 : byte_levels[l].index.rank(byte, start));
            idx = base_c + (idx == 0 ? 0 : byte_levels[l].index.rank(byte, idx));
        }

        size_type r = (idx >= start) ? (idx - start) : 0;
        size_type occ = r + 1;
        if (occ > n_elems) return {0, 0};

        size_type leaf_pos = start + r;
        for (int l = k_byte - 1; l >= 0; --l) {
            uint8_t byte = (c >> ((k_byte - 1 - l) * 8)) & 0xFF;
            leaf_pos = byte_levels[l].index.select(byte, leaf_pos - byte_levels[l].C[byte]);
        }
        if (leaf_pos >= n) return {0, 0};
        return {leaf_pos, r};
    }

    // Count occurrences of val in [left..right] without computing global bucket start
    inline size_type range_count(size_type left, size_type right, value_type val) const {
        if (__builtin_expect(left > right || val > max_val, 0)) return 0;
        if (__builtin_expect(right >= n, 0)) right = n - 1;

        size_type cur_l = left;
        size_type cur_r = right + 1;
        for (int l = 0; l < k_byte; ++l) {
            uint8_t byte = (val >> ((k_byte - 1 - l) * 8)) & 0xFF;
            uint64_t base_c = byte_levels[l].C[byte];
            const auto* next_idx = (l + 1 < k_byte) ? &byte_levels[l + 1].index : nullptr;
            uint8_t next_b = (l + 1 < k_byte) ? ((val >> ((k_byte - 2 - l) * 8)) & 0xFF) : 0;
            auto [rl, rr] = byte_levels[l].index.rank_pair_prefetch_next(byte, cur_l, cur_r, next_idx, next_b, base_c);
            if (rl >= rr) return 0;
            cur_l = base_c + rl;
            cur_r = base_c + rr;
        }
        return cur_r - cur_l;
    }

    // Backward step: single-pass joint tracking of left and right boundaries
    inline std::pair<size_type, size_type> backward_step(size_type left, size_type right, value_type val) const {
        if (__builtin_expect(left > right || val > max_val, 0)) return {1, 0};
        if (__builtin_expect(right >= n, 0)) right = n - 1;

        size_type cur_l = left;
        size_type cur_r = right + 1;

        for (int l = 0; l < k_byte; ++l) {
            uint8_t byte = (val >> ((k_byte - 1 - l) * 8)) & 0xFF;
            uint64_t base_c = byte_levels[l].C[byte];
            const auto* next_idx = (l + 1 < k_byte) ? &byte_levels[l + 1].index : nullptr;
            uint8_t next_b = (l + 1 < k_byte) ? ((val >> ((k_byte - 2 - l) * 8)) & 0xFF) : 0;

            auto [rl, rr] = byte_levels[l].index.rank_pair_prefetch_next(byte, cur_l, cur_r, next_idx, next_b, base_c);
            if (rl >= rr) return {1, 0};

            cur_l = base_c + rl;
            cur_r = base_c + rr;
        }

        size_type start = byte_levels[0].C[(val >> ((k_byte - 1) * 8)) & 0xFF];
        for (int l = 1; l < k_byte; ++l) {
            uint8_t byte = (val >> ((k_byte - 1 - l) * 8)) & 0xFF;
            uint64_t base_c = byte_levels[l].C[byte];
            const auto* next_idx = (l + 1 < k_byte) ? &byte_levels[l + 1].index : nullptr;
            uint8_t next_b = (l + 1 < k_byte) ? ((val >> ((k_byte - 2 - l) * 8)) & 0xFF) : 0;
            start = base_c + (start == 0 ? 0 : byte_levels[l].index.rank_prefetch_next(byte, start, next_idx, next_b, base_c));
        }

        size_type r_l = (cur_l >= start) ? (cur_l - start) : 0;
        size_type r_r = (cur_r >= start) ? (cur_r - start) : 0;
        return {r_l, r_r - 1};
    }

    template <class Cache>
    inline std::pair<size_type, size_type> backward_step(size_type left, size_type right, value_type val, const Cache& cache) const {
        if (__builtin_expect(left > right || val > max_val, 0)) return {1, 0};
        if (__builtin_expect(right >= n, 0)) right = n - 1;

        if (cache.cached_ans != val || val == 0 || k_byte == 0) {
            return backward_step(left, right, val);
        }

        const int last = k_byte - 1;
        size_type cur_l = cache.l_stack[last];
        size_type cur_r = cache.r_stack[last] + 1;
        uint8_t byte = val & 0xFF;
        uint64_t base_c = byte_levels[last].C[byte];

        auto [rl, rr] = byte_levels[last].index.rank_pair(byte, cur_l, cur_r);
        if (rl >= rr) return {1, 0};
        cur_l = base_c + rl;
        cur_r = base_c + rr;

        size_type start = byte_levels[0].C[(val >> ((k_byte - 1) * 8)) & 0xFF];
        for (int l = 1; l < k_byte; ++l) {
            uint8_t b = (val >> ((k_byte - 1 - l) * 8)) & 0xFF;
            start = byte_levels[l].C[b] + (start == 0 ? 0 : byte_levels[l].index.rank(b, start));
        }

        size_type r_l = (cur_l >= start) ? (cur_l - start) : 0;
        size_type r_r = (cur_r >= start) ? (cur_r - start) : 0;
        return {r_l, r_r - 1};
    }

    inline uint32_t find_symbol_ge_no_rank(int l_byte, size_type l, size_type r, uint32_t min_target) const {
        if (__builtin_expect(min_target > 255, 0)) return 256;

        const auto& lvl = byte_levels[l_byte];
        size_type b_l = l / B_SIZE;
        size_type b_r = r / B_SIZE;

        if (b_l == b_r || b_l + 1 == b_r) {
            return lvl.index.simd_scan_min_ge(l, r, static_cast<uint8_t>(min_target));
        }

        uint32_t target_int = lvl.index.block_count(b_r, static_cast<uint8_t>(min_target)) -
                              lvl.index.block_count(b_l + 1, static_cast<uint8_t>(min_target));
        if (target_int > 0) return min_target;

        size_type left_tail_end = (b_l + 1) * B_SIZE - 1;
        size_type right_tail_start = b_r * B_SIZE;

        uint32_t v_left = lvl.index.simd_scan_min_ge(l, left_tail_end, static_cast<uint8_t>(min_target));
        if (v_left == min_target) return min_target;

        uint32_t v_right = lvl.index.simd_scan_min_ge(right_tail_start, r, static_cast<uint8_t>(min_target));
        if (v_right == min_target) return min_target;

        uint32_t v_tail = std::min(v_left, v_right);
        if (v_tail < 256 && v_tail == min_target + 1) return v_tail;

        uint32_t cand_limit = std::min(v_tail, 256U);
        uint32_t best_cand = (min_target + 1 < cand_limit)
                                 ? lvl.index.find_first_block_cand(b_l + 1, b_r, min_target + 1, cand_limit)
                                 : cand_limit;
        if (best_cand == cand_limit) best_cand = v_tail;
        return best_cand;
    }

    inline std::pair<uint8_t, std::pair<size_type, size_type>> find_first_symbol_ge(
        int l_byte, size_type l, size_type r, uint32_t min_target) const {
        uint32_t best_b = find_symbol_ge_no_rank(l_byte, l, r, min_target);
        if (best_b < 256) {
            uint8_t b = static_cast<uint8_t>(best_b);
            const auto* next_idx = (l_byte + 1 < k_byte) ? &byte_levels[l_byte + 1].index : nullptr;
            auto [rl, rr] = byte_levels[l_byte].index.rank_pair_prefetch_data(
                b, l, r + 1, next_idx, byte_levels[l_byte].C[b]);
            return {b, {rl, rr}};
        }
        return {255, {0, 0}};
    }

    // Range minimum query: minimum value in [l..r]
    value_type range_minimum_query(size_type l, size_type r) const {
        if (l > r || l >= n) return 0;
        if (r >= n) r = n - 1;
        return range_min_from_level(0, l, r, 0);
    }

private:
    inline value_type extract_single_from(int d, size_type idx, value_type prefix) const {
        value_type res = prefix;
        for (int ld = d; ld < k_byte; ++ld) {
            uint8_t b = byte_levels[ld].index.access(idx);
            res = (res << 8) | b;
            if (ld + 1 < k_byte) {
                idx = byte_levels[ld].C[b] + byte_levels[ld].index.rank(b, idx);
            }
        }
        return res;
    }

    value_type range_min_from_level(int d, size_type l, size_type r, value_type prefix) const {
        if (l > r) return 0;
        value_type res = prefix;

        for (int l_byte = d; l_byte < k_byte; ++l_byte) {
            if (l == r) {
                return extract_single_from(l_byte, l, res);
            }
            if (l_byte + 1 == k_byte) {
                uint32_t min_b = find_symbol_ge_no_rank(l_byte, l, r, 0);
                return (min_b < 256) ? ((res << 8) | min_b) : 0;
            }
            auto [min_b, ranks] = find_first_symbol_ge(l_byte, l, r, 0);
            if (ranks.second <= ranks.first) return 0;
            res = (res << 8) | min_b;
            l = byte_levels[l_byte].C[min_b] + ranks.first;
            r = byte_levels[l_byte].C[min_b] + ranks.second - 1;
        }
        return res;
    }

    value_type range_next_value_helper(int d, value_type x, size_type l, size_type r, value_type prefix) const {
        if (l > r) return 0;
        if (d == static_cast<int>(total_levels)) return prefix;

        if (l == r) {
            value_type res = prefix;
            size_type idx = l;
            bool equal_so_far = true;
            for (int ld = d; ld < k_byte; ++ld) {
                uint8_t b = byte_levels[ld].index.access(idx);
                if (equal_so_far) {
                    uint8_t target_b = (x >> ((k_byte - 1 - ld) * 8)) & 0xFF;
                    if (b < target_b) return 0;
                    if (b > target_b) equal_so_far = false;
                }
                res = (res << 8) | b;
                if (ld + 1 < k_byte) {
                    idx = byte_levels[ld].C[b] + byte_levels[ld].index.rank(b, idx);
                }
            }
            return res;
        }

        int l_byte = d;
        uint8_t target_b = (x >> ((k_byte - 1 - l_byte) * 8)) & 0xFF;
        if (l_byte + 1 == k_byte) {
            uint32_t sym = find_symbol_ge_no_rank(l_byte, l, r, target_b);
            return (sym < 256) ? ((prefix << 8) | sym) : 0;
        }

        auto [sym, ranks] = find_first_symbol_ge(l_byte, l, r, target_b);
        if (ranks.second <= ranks.first) return 0;

        if (sym == target_b) {
            size_type next_l = byte_levels[l_byte].C[target_b] + ranks.first;
            size_type next_r = byte_levels[l_byte].C[target_b] + ranks.second - 1;
            value_type ans = range_next_value_helper(d + 1, x, next_l, next_r, (prefix << 8) | target_b);
            if (ans != 0) return ans;

            if (target_b < 255) {
                auto [next_b, next_ranks] = find_first_symbol_ge(l_byte, l, r, static_cast<uint32_t>(target_b) + 1);
                if (next_ranks.second > next_ranks.first) {
                    size_type n_l = byte_levels[l_byte].C[next_b] + next_ranks.first;
                    size_type n_r = byte_levels[l_byte].C[next_b] + next_ranks.second - 1;
                    return range_min_from_level(d + 1, n_l, n_r, (prefix << 8) | next_b);
                }
            }
            return 0;
        } else {
            size_type next_l = byte_levels[l_byte].C[sym] + ranks.first;
            size_type next_r = byte_levels[l_byte].C[sym] + ranks.second - 1;
            return range_min_from_level(d + 1, next_l, next_r, (prefix << 8) | sym);
        }
    }

    template <class Callback>
    bool for_each_value_helper(int d, size_type l, size_type r, value_type prefix, Callback& cb) const {
        if (l > r) return true;
        if (d == static_cast<int>(total_levels)) {
            return cb(prefix);
        }
        if (l == r) {
            value_type val = prefix;
            size_type idx = l;
            for (int ld = d; ld < static_cast<int>(total_levels); ++ld) {
                uint8_t b = byte_levels[ld].index.access(idx);
                val = (val << 8) | b;
                if (ld + 1 < static_cast<int>(total_levels)) {
                    idx = byte_levels[ld].C[b] + byte_levels[ld].index.rank(b, idx);
                }
            }
            return cb(val);
        }
        const auto& lvl = byte_levels[d];
        uint64_t present[4];
        lvl.index.collect_present_bytes(l, r, present);

        if (d + 1 == static_cast<int>(total_levels)) {
            for (int word = 0; word < 4; ++word) {
                uint64_t mask = present[word];
                while (mask) {
                    int bit = __builtin_ctzll(mask);
                    uint8_t b = static_cast<uint8_t>(word * 64 + bit);
                    mask &= mask - 1;
                    if (!cb((prefix << 8) | b)) return false;
                }
            }
            return true;
        }

        const int distinct_cnt = __builtin_popcountll(present[0]) + __builtin_popcountll(present[1]) +
                                 __builtin_popcountll(present[2]) + __builtin_popcountll(present[3]);
        if (distinct_cnt >= 8) {
            alignas(32) uint32_t ranks_l[256], ranks_r[256];
            lvl.index.rank_all_at(l, ranks_l);
            lvl.index.rank_all_at(r + 1, ranks_r);
            for (int word = 0; word < 4; ++word) {
                uint64_t mask = present[word];
                while (mask) {
                    int bit = __builtin_ctzll(mask);
                    uint8_t b = static_cast<uint8_t>(word * 64 + bit);
                    if (!for_each_value_helper(d + 1, lvl.C[b] + ranks_l[b],
                                               lvl.C[b] + ranks_r[b] - 1, (prefix << 8) | b, cb)) {
                        return false;
                    }
                    mask &= mask - 1;
                }
            }
            return true;
        }
        for (int word = 0; word < 4; ++word) {
            uint64_t mask = present[word];
            while (mask) {
                int bit = __builtin_ctzll(mask);
                uint8_t b = static_cast<uint8_t>(word * 64 + bit);
                auto [rl, rr] = lvl.index.rank_pair(b, l, r + 1);
                if (!for_each_value_helper(d + 1, lvl.C[b] + rl,
                                           lvl.C[b] + rr - 1, (prefix << 8) | b, cb)) {
                    return false;
                }
                mask &= mask - 1;
            }
        }
        return true;
    }

    template <class Cache>
    value_type range_min_from_level_cached(int d, size_type l, size_type r, value_type prefix, Cache& cache) const {
        if (l > r) return 0;
        value_type res = prefix;
        for (int l_byte = d; l_byte < k_byte; ++l_byte) {
            cache.l_stack[l_byte] = l;
            cache.r_stack[l_byte] = r;
            if (l == r) {
                size_type idx = l;
                for (int ld = l_byte; ld < k_byte; ++ld) {
                    cache.l_stack[ld] = idx;
                    cache.r_stack[ld] = idx;
                    uint8_t b = byte_levels[ld].index.access(idx);
                    res = (res << 8) | b;
                    if (ld + 1 < k_byte) {
                        idx = byte_levels[ld].C[b] + byte_levels[ld].index.rank(b, idx);
                    }
                }
                return res;
            }
            if (l_byte + 1 == k_byte) {
                uint32_t min_b = find_symbol_ge_no_rank(l_byte, l, r, 0);
                return (min_b < 256) ? ((res << 8) | min_b) : 0;
            }
            auto [min_b, ranks] = find_first_symbol_ge(l_byte, l, r, 0);
            if (ranks.second <= ranks.first) return 0;
            res = (res << 8) | min_b;
            l = byte_levels[l_byte].C[min_b] + ranks.first;
            r = byte_levels[l_byte].C[min_b] + ranks.second - 1;
        }
        return res;
    }

    template <class Cache>
    value_type range_next_value_helper_cached(int d, value_type x, size_type l, size_type r, value_type prefix, Cache& cache) const {
        if (l > r) return 0;
        if (d == static_cast<int>(total_levels)) return prefix;
        cache.l_stack[d] = l;
        cache.r_stack[d] = r;

        if (l == r) {
            value_type res = prefix;
            size_type idx = l;
            bool equal_so_far = true;
            for (int ld = d; ld < k_byte; ++ld) {
                cache.l_stack[ld] = idx;
                cache.r_stack[ld] = idx;
                uint8_t b = byte_levels[ld].index.access(idx);
                if (equal_so_far) {
                    uint8_t target_b = (x >> ((k_byte - 1 - ld) * 8)) & 0xFF;
                    if (b < target_b) return 0;
                    if (b > target_b) equal_so_far = false;
                }
                res = (res << 8) | b;
                if (ld + 1 < k_byte) {
                    idx = byte_levels[ld].C[b] + byte_levels[ld].index.rank(b, idx);
                }
            }
            return res;
        }

        int l_byte = d;
        uint8_t target_b = (x >> ((k_byte - 1 - l_byte) * 8)) & 0xFF;
        if (l_byte + 1 == k_byte) {
            uint32_t sym = find_symbol_ge_no_rank(l_byte, l, r, target_b);
            return (sym < 256) ? ((prefix << 8) | sym) : 0;
        }

        auto [sym, ranks] = find_first_symbol_ge(l_byte, l, r, target_b);
        if (ranks.second <= ranks.first) return 0;

        if (sym == target_b) {
            size_type next_l = byte_levels[l_byte].C[target_b] + ranks.first;
            size_type next_r = byte_levels[l_byte].C[target_b] + ranks.second - 1;
            value_type ans = range_next_value_helper_cached(d + 1, x, next_l, next_r, (prefix << 8) | target_b, cache);
            if (ans != 0) return ans;

            if (target_b < 255) {
                auto [next_b, next_ranks] = find_first_symbol_ge(l_byte, l, r, static_cast<uint32_t>(target_b) + 1);
                if (next_ranks.second > next_ranks.first) {
                    size_type n_l = byte_levels[l_byte].C[next_b] + next_ranks.first;
                    size_type n_r = byte_levels[l_byte].C[next_b] + next_ranks.second - 1;
                    return range_min_from_level_cached(d + 1, n_l, n_r, (prefix << 8) | next_b, cache);
                }
            }
            return 0;
        } else {
            size_type next_l = byte_levels[l_byte].C[sym] + ranks.first;
            size_type next_r = byte_levels[l_byte].C[sym] + ranks.second - 1;
            return range_min_from_level_cached(d + 1, next_l, next_r, (prefix << 8) | sym, cache);
        }
    }

public:
    template <class Cache>
    value_type range_minimum_query(size_type l, size_type r, Cache& cache) const {
        if (l > r || l >= n) {
            cache.cached_ans = 0;
            return 0;
        }
        if (r >= n) r = n - 1;
        value_type ans = range_min_from_level_cached(0, l, r, 0, cache);
        cache.cached_ans = ans;
        return ans;
    }

    // Range next value: smallest value >= x in [l..r]
    value_type range_next_value(value_type x, size_type l, size_type r) const {
        if (l > r || l >= n || x > max_val) return 0;
        if (r >= n) r = n - 1;
        return range_next_value_helper(0, x, l, r, 0);
    }

    // Prefix-cached range next value for monotonic/clustered consecutive leaps on [l..r]
    template <class Cache>
    value_type range_next_value(value_type x, size_type l, size_type r, Cache& cache) const {
        if (l > r || l >= n || x > max_val) {
            cache.cached_ans = 0;
            return 0;
        }
        if (r >= n) r = n - 1;

        const int max_d = static_cast<int>(k_byte) - 1;
        int start_d = 0;
        value_type prefix = 0;
        if (cache.cached_ans != 0) {
            while (start_d < max_d) {
                int shift = (k_byte - 1 - start_d) * 8;
                uint8_t bx = (x >> shift) & 0xFF;
                uint8_t bc = (cache.cached_ans >> shift) & 0xFF;
                if (bx != bc) break;
                prefix = (prefix << 8) | bx;
                ++start_d;
            }
        } else {
            cache.l_stack[0] = l;
            cache.r_stack[0] = r;
        }

        value_type ans = range_next_value_helper_cached(
            start_d, x, cache.l_stack[start_d], cache.r_stack[start_d], prefix, cache);
        if (ans == 0 && start_d > 0) {
            for (int d = start_d - 1; d >= 0; --d) {
                int shift = (k_byte - 1 - d) * 8;
                uint8_t target_b = (x >> shift) & 0xFF;
                if (target_b < 255) {
                    auto [next_b, next_ranks] = find_first_symbol_ge(
                        d, cache.l_stack[d], cache.r_stack[d], static_cast<uint32_t>(target_b) + 1);
                    if (next_ranks.second > next_ranks.first) {
                        size_type n_l = byte_levels[d].C[next_b] + next_ranks.first;
                        size_type n_r = byte_levels[d].C[next_b] + next_ranks.second - 1;
                        value_type up_prefix = x >> (shift + 8);
                        ans = range_min_from_level_cached(d + 1, n_l, n_r, (up_prefix << 8) | next_b, cache);
                        break;
                    }
                }
            }
        }

        cache.cached_ans = ans;
        return ans;
    }

    // Stream all distinct values in [l..r] in ascending order via compile-time callback
    template <class Callback>
    bool for_each_value_in_range(size_type l, size_type r, Callback&& cb) const {
        if (l > r || l >= n) return true;
        if (r >= n) r = n - 1;
        return for_each_value_helper(0, l, r, 0, cb);
    }

    // All distinct values in [l..r] in ascending order
    std::vector<value_type> all_values_in_range(size_type l, size_type r) const {
        std::vector<value_type> res;
        for_each_value_in_range(l, r, [&res](value_type v) {
            res.push_back(v);
            return true;
        });
        return res;
    }

    // Serialization utilities
    template <class T>
    static size_type write_vec(const std::vector<T>& vec, std::ostream& out,
                               sdsl::structure_tree_node* v = nullptr, std::string name = "") {
        size_type written_bytes = 0;
        size_t sz = vec.size();
        written_bytes += sdsl::write_member(sz, out, v, name + "_size");
        if (sz > 0) {
            out.write(reinterpret_cast<const char*>(vec.data()), sz * sizeof(T));
            written_bytes += sz * sizeof(T);
        }
        return written_bytes;
    }

    template <class T>
    static void read_vec(std::vector<T>& vec, std::istream& in) {
        size_t sz = 0;
        sdsl::read_member(sz, in);
        vec.resize(sz);
        if (sz > 0) {
            in.read(reinterpret_cast<char*>(vec.data()), sz * sizeof(T));
        }
    }

    size_type serialize(std::ostream& out, sdsl::structure_tree_node* v = nullptr, std::string name = "") const {
        sdsl::structure_tree_node* child = sdsl::structure_tree::add_child(v, name, sdsl::util::class_name(*this));
        size_type written_bytes = 0;
        written_bytes += sdsl::write_member(n, out, child, "n");
        written_bytes += sdsl::write_member(w, out, child, "w");
        written_bytes += sdsl::write_member(k_byte, out, child, "k_byte");
        written_bytes += sdsl::write_member(max_val, out, child, "max_val");

        for (int l = 0; l < k_byte; ++l) {
            if constexpr (std::is_same_v<ByteRank<B_SIZE, 65536>, detail::BidirectionalByteRank<B_SIZE, 65536>>) {
                written_bytes += sdsl::write_member(byte_levels[l].index.n, out, child, "byte_n");
                written_bytes += write_vec(byte_levels[l].index.data, out, child, "byte_data");
                written_bytes += write_vec(byte_levels[l].C, out, child, "byte_C");
                written_bytes += write_vec(byte_levels[l].index.superblocks, out, child, "byte_superblocks");
                written_bytes += write_vec(byte_levels[l].index.blocks, out, child, "byte_blocks");
            } else {
                written_bytes += write_vec(byte_levels[l].C, out, child, "byte_C");
                written_bytes += byte_levels[l].index.serialize(out);
            }
        }

        sdsl::structure_tree::add_size(child, written_bytes);
        return written_bytes;
    }

    void load(std::istream& in) {
        sdsl::read_member(n, in);
        sdsl::read_member(w, in);
        sdsl::read_member(k_byte, in);
        sdsl::read_member(max_val, in);
        total_levels = max_level = k_byte;

        byte_levels.resize(k_byte);
        for (int l = 0; l < k_byte; ++l) {
            if constexpr (std::is_same_v<ByteRank<B_SIZE, 65536>, detail::BidirectionalByteRank<B_SIZE, 65536>>) {
                sdsl::read_member(byte_levels[l].index.n, in);
                read_vec(byte_levels[l].index.data, in);
                read_vec(byte_levels[l].C, in);
                read_vec(byte_levels[l].index.superblocks, in);
                read_vec(byte_levels[l].index.blocks, in);
            } else {
                read_vec(byte_levels[l].C, in);
                byte_levels[l].index.load(in);
            }
        }
    }

    // Dummy methods for SDSL / VEO template safety
    node_type root() const { return {0, n, 0, 0}; }
    bool is_leaf(const node_type& v) const { return v.level >= max_level; }

    std::array<node_type, 2> expand(const node_type& v) const {
        node_type left = v, right = v;
        left.level++;
        right.level++;
        return {left, right};
    }

    std::array<sdsl::range_type, 2> expand(const node_type&, const sdsl::range_type&) const {
        return {sdsl::range_type{1, 0}, sdsl::range_type{1, 0}};
    }

    std::array<node_type, 2> my_expand(const node_type& v, const sdsl::range_type&,
                                       sdsl::range_type& left_int, sdsl::range_type& right_int,
                                       size_type& rank_b) const {
        left_int = {1, 0};
        right_int = {1, 0};
        rank_b = 0;
        node_type left = v, right = v;
        left.level++;
        right.level++;
        return {left, right};
    }
};

} // namespace cgd::ring

#endif // CGD_RING_STORAGE_BYTE_WM_HPP
