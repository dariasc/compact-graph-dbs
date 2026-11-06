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
#include <utility>
#include <vector>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC target("avx2,bmi2")
#endif

namespace cgd::ring {

template <size_t B_SIZE = 2048>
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
        detail::BidirectionalByteRank<B_SIZE> index;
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
            idx = byte_levels[l].C[byte] + (idx == 0 ? 0 : byte_levels[l].index.rank(byte, idx));
        }
        return idx;
    }

    // Access operator[]: symbol at 0-indexed position idx
    inline value_type operator[](size_type idx) const {
        assert(idx < n);
        value_type val = 0;
        for (int l = 0; l < k_byte; ++l) {
            uint8_t byte = byte_levels[l].index.data[idx];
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
            start = base_c + (start == 0 ? 0 : byte_levels[l].index.rank(byte, start));
            idx = base_c + (idx == 0 ? 0 : byte_levels[l].index.rank(byte, idx));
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
            start = base_c + (start == 0 ? 0 : byte_levels[l].index.rank(byte, start));
            end = base_c + byte_levels[l].index.rank(byte, end);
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
            uint8_t byte = byte_levels[l].index.data[cur_pos];
            val = (val << 8) | byte;
            uint64_t base_c = byte_levels[l].C[byte];
            start = base_c + (start == 0 ? 0 : byte_levels[l].index.rank(byte, start));
            cur_pos = base_c + (cur_pos == 0 ? 0 : byte_levels[l].index.rank(byte, cur_pos));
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

    // Backward step: single-pass joint tracking of left and right boundaries
    inline std::pair<size_type, size_type> backward_step(size_type left, size_type right, value_type val) const {
        if (__builtin_expect(left > right || val > max_val, 0)) return {1, 0};
        if (__builtin_expect(right >= n, 0)) right = n - 1;

        size_type cur_l = left;
        size_type cur_r = right + 1;
        size_type start = 0;

        for (int l = 0; l < k_byte; ++l) {
            uint8_t byte = (val >> ((k_byte - 1 - l) * 8)) & 0xFF;
            uint64_t base_c = byte_levels[l].C[byte];

            start = base_c + (start == 0 ? 0 : byte_levels[l].index.rank(byte, start));
            if (cur_l == cur_r) {
                cur_l = base_c + (cur_l == 0 ? 0 : byte_levels[l].index.rank(byte, cur_l));
                cur_r = cur_l;
            } else {
                cur_l = base_c + (cur_l == 0 ? 0 : byte_levels[l].index.rank(byte, cur_l));
                cur_r = base_c + (cur_r == 0 ? 0 : byte_levels[l].index.rank(byte, cur_r));
            }
        }

        size_type r_l = (cur_l >= start) ? (cur_l - start) : 0;
        size_type r_r = (cur_r >= start) ? (cur_r - start) : 0;
        return {r_l, r_r - 1};
    }

    inline std::pair<uint8_t, std::pair<size_type, size_type>> find_first_symbol_ge(
        int l_byte, size_type l, size_type r, uint32_t min_target) const {
        if (min_target > 255) return {255, {0, 0}};

        size_type len = r - l + 1;
        if (len <= 8) {
            const uint8_t* ptr = byte_levels[l_byte].index.data.data();
            uint32_t best_b = 256;
            for (size_type i = l; i <= r; ++i) {
                uint8_t b = ptr[i];
                if (b >= min_target && b < best_b) {
                    best_b = b;
                    if (best_b == min_target) break;
                }
            }
            if (best_b < 256) {
                uint8_t b = static_cast<uint8_t>(best_b);
                size_type rl = byte_levels[l_byte].index.rank(b, l);
                size_type rr = byte_levels[l_byte].index.rank(b, r + 1);
                return {b, {rl, rr}};
            }
            return {255, {0, 0}};
        }

        if (r - l < 64) {
            const uint8_t* ptr = byte_levels[l_byte].index.data.data() + l;
            uint32_t best_b = 256;

            if (len <= 32) {
                alignas(32) uint8_t buf[32];
                std::memset(buf, 0xFF, 32);
                std::memcpy(buf, ptr, len);
                __m256i v = _mm256_load_si256(reinterpret_cast<const __m256i*>(buf));
                __m256i tgt = _mm256_set1_epi8(static_cast<uint8_t>(min_target));
                __m256i ge = _mm256_cmpeq_epi8(_mm256_max_epu8(v, tgt), v);
                __m256i filtered = _mm256_blendv_epi8(_mm256_set1_epi8(0xFF), v, ge);

                __m128i m128 = _mm_min_epu8(_mm256_castsi256_si128(filtered), _mm256_extracti128_si256(filtered, 1));
                m128 = _mm_min_epu8(m128, _mm_srli_si128(m128, 8));
                m128 = _mm_min_epu8(m128, _mm_srli_si128(m128, 4));
                m128 = _mm_min_epu8(m128, _mm_srli_si128(m128, 2));
                m128 = _mm_min_epu8(m128, _mm_srli_si128(m128, 1));
                uint8_t mb = _mm_extract_epi8(m128, 0);
                if (mb < 255) {
                    best_b = mb;
                } else if (min_target <= 255) {
                    for (size_type i = 0; i < len; ++i) {
                        if (ptr[i] == 255) { best_b = 255; break; }
                    }
                }
            } else {
                alignas(32) uint8_t buf[64];
                std::memset(buf, 0xFF, 64);
                std::memcpy(buf, ptr, len);
                __m256i v0 = _mm256_load_si256(reinterpret_cast<const __m256i*>(buf));
                __m256i v1 = _mm256_load_si256(reinterpret_cast<const __m256i*>(buf + 32));
                __m256i tgt = _mm256_set1_epi8(static_cast<uint8_t>(min_target));

                __m256i ge0 = _mm256_cmpeq_epi8(_mm256_max_epu8(v0, tgt), v0);
                __m256i ge1 = _mm256_cmpeq_epi8(_mm256_max_epu8(v1, tgt), v1);
                __m256i f0 = _mm256_blendv_epi8(_mm256_set1_epi8(0xFF), v0, ge0);
                __m256i f1 = _mm256_blendv_epi8(_mm256_set1_epi8(0xFF), v1, ge1);

                __m256i v_min = _mm256_min_epu8(f0, f1);
                __m128i m128 = _mm_min_epu8(_mm256_castsi256_si128(v_min), _mm256_extracti128_si256(v_min, 1));
                m128 = _mm_min_epu8(m128, _mm_srli_si128(m128, 8));
                m128 = _mm_min_epu8(m128, _mm_srli_si128(m128, 4));
                m128 = _mm_min_epu8(m128, _mm_srli_si128(m128, 2));
                m128 = _mm_min_epu8(m128, _mm_srli_si128(m128, 1));
                uint8_t mb = _mm_extract_epi8(m128, 0);
                if (mb < 255) {
                    best_b = mb;
                } else if (min_target <= 255) {
                    for (size_type i = 0; i < len; ++i) {
                        if (ptr[i] == 255) { best_b = 255; break; }
                    }
                }
            }

            if (best_b < 256) {
                uint8_t b = static_cast<uint8_t>(best_b);
                size_type rl = byte_levels[l_byte].index.rank(b, l);
                size_type rr = byte_levels[l_byte].index.rank(b, r + 1);
                return {b, {rl, rr}};
            }
            return {255, {0, 0}};
        }

        for (uint32_t cand = min_target; cand < 256; ++cand) {
            if (byte_levels[l_byte].C[cand + 1] == byte_levels[l_byte].C[cand]) continue;
            size_type rl = byte_levels[l_byte].index.rank(cand, l);
            size_type rr = byte_levels[l_byte].index.rank(cand, r + 1);
            if (rr > rl) {
                return {static_cast<uint8_t>(cand), {rl, rr}};
            }
        }
        return {255, {0, 0}};
    }

    // Range minimum query: minimum value in [l..r]
    value_type range_minimum_query(size_type l, size_type r) const {
        if (l > r || l >= n) return 0;
        if (r >= n) r = n - 1;
        uint64_t res = 0;

        for (int d = 0; d < k_byte; ++d) {
            auto [min_b, ranks] = find_first_symbol_ge(d, l, r, 0);
            if (ranks.second <= ranks.first) return 0;
            res = (res << 8) | min_b;
            l = byte_levels[d].C[min_b] + ranks.first;
            r = byte_levels[d].C[min_b] + ranks.second - 1;
        }

        return res;
    }

private:
    value_type range_min_from_level(int d, size_type l, size_type r, value_type prefix) const {
        if (l > r) return 0;
        value_type res = prefix;

        for (int l_byte = d; l_byte < k_byte; ++l_byte) {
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

        int l_byte = d;
        uint8_t target_b = (x >> ((k_byte - 1 - l_byte) * 8)) & 0xFF;

        // Step 1: Check if target_b is present
        size_type r_l = byte_levels[l_byte].index.rank(target_b, l);
        size_type r_r = byte_levels[l_byte].index.rank(target_b, r + 1);
        if (r_r > r_l) {
            size_type next_l = byte_levels[l_byte].C[target_b] + r_l;
            size_type next_r = byte_levels[l_byte].C[target_b] + r_r - 1;
            value_type ans = range_next_value_helper(d + 1, x, next_l, next_r, (prefix << 8) | target_b);
            if (ans != 0) return ans;
        }

        // Step 2: Target byte was not present or returned 0.
        // Find smallest byte strictly greater than target_b in [l..r]
        if (target_b < 255) {
            auto [next_b, ranks] = find_first_symbol_ge(l_byte, l, r, static_cast<uint32_t>(target_b) + 1);
            if (ranks.second > ranks.first) {
                size_type next_l = byte_levels[l_byte].C[next_b] + ranks.first;
                size_type next_r = byte_levels[l_byte].C[next_b] + ranks.second - 1;
                return range_min_from_level(d + 1, next_l, next_r, (prefix << 8) | next_b);
            }
        }
        return 0;
    }

    void all_values_helper(int d, size_type l, size_type r, value_type prefix, std::vector<value_type>& out) const {
        if (l > r) return;
        if (d == static_cast<int>(total_levels)) {
            out.push_back(prefix);
            return;
        }
        int l_byte = d;
        uint64_t present[4] = {0, 0, 0, 0};
        const uint8_t* ptr = byte_levels[l_byte].index.data.data();
        size_type i = l;
        for (; i + 4 <= r + 1; i += 4) {
            uint8_t b0 = ptr[i], b1 = ptr[i+1], b2 = ptr[i+2], b3 = ptr[i+3];
            present[b0 / 64] |= (1ULL << (b0 % 64));
            present[b1 / 64] |= (1ULL << (b1 % 64));
            present[b2 / 64] |= (1ULL << (b2 % 64));
            present[b3 / 64] |= (1ULL << (b3 % 64));
        }
        for (; i <= r; ++i) {
            uint8_t b = ptr[i];
            present[b / 64] |= (1ULL << (b % 64));
        }
        if (d + 1 == static_cast<int>(total_levels)) {
            for (int word = 0; word < 4; ++word) {
                uint64_t mask = present[word];
                while (mask) {
                    int bit = __builtin_ctzll(mask);
                    uint8_t b = static_cast<uint8_t>(word * 64 + bit);
                    mask &= mask - 1;
                    out.push_back((prefix << 8) | b);
                }
            }
            return;
        }
        for (int word = 0; word < 4; ++word) {
            uint64_t mask = present[word];
            while (mask) {
                int bit = __builtin_ctzll(mask);
                uint8_t b = static_cast<uint8_t>(word * 64 + bit);
                size_type rl = byte_levels[l_byte].index.rank(b, l);
                size_type rr = byte_levels[l_byte].index.rank(b, r + 1);
                all_values_helper(d + 1, byte_levels[l_byte].C[b] + rl,
                                  byte_levels[l_byte].C[b] + rr - 1, (prefix << 8) | b, out);
                mask &= mask - 1;
            }
        }
    }

public:
    // Range next value: smallest value >= x in [l..r]
    value_type range_next_value(value_type x, size_type l, size_type r) const {
        if (l > r || l >= n || x > max_val) return 0;
        if (r >= n) r = n - 1;
        return range_next_value_helper(0, x, l, r, 0);
    }

    // All distinct values in [l..r] in ascending order
    std::vector<value_type> all_values_in_range(size_type l, size_type r) const {
        std::vector<value_type> res;
        if (l > r || l >= n) return res;
        if (r >= n) r = n - 1;
        all_values_helper(0, l, r, 0, res);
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
            written_bytes += sdsl::write_member(byte_levels[l].index.n, out, child, "byte_n");
            written_bytes += write_vec(byte_levels[l].index.data, out, child, "byte_data");
            written_bytes += write_vec(byte_levels[l].C, out, child, "byte_C");
            written_bytes += write_vec(byte_levels[l].index.superblocks, out, child, "byte_superblocks");
            written_bytes += write_vec(byte_levels[l].index.blocks, out, child, "byte_blocks");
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
            sdsl::read_member(byte_levels[l].index.n, in);
            read_vec(byte_levels[l].index.data, in);
            read_vec(byte_levels[l].C, in);
            read_vec(byte_levels[l].index.superblocks, in);
            read_vec(byte_levels[l].index.blocks, in);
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
