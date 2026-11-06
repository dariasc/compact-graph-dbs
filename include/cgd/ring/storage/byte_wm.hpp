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
    value_type operator[](size_type idx) const {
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
        size_type count = rank(n, val);
        if (k_occ >= count) return n;

        size_type start = start_pos(val);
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
        size_type r = rank(i, c);
        size_type occ = r + 1;
        if (occ > n_elems) return {0, 0};
        size_type pos = select(occ, c);
        if (pos >= n) return {0, 0};
        return {pos, r};
    }

    // Backward step: single-pass joint tracking of left and right boundaries
    inline std::pair<size_type, size_type> backward_step(size_type left, size_type right, value_type val) const {
        if (__builtin_expect(val > max_val, 0)) return {0, 0};
        if (__builtin_expect(left > right, 0)) return {rank(left, val), rank(left, val) - 1};
        if (__builtin_expect(right >= n, 0)) right = n - 1;

        size_type cur_l = left;
        size_type cur_r = right + 1;
        size_type start = 0;

        for (int l = 0; l < k_byte; ++l) {
            uint8_t byte = (val >> ((k_byte - 1 - l) * 8)) & 0xFF;
            uint64_t base_c = byte_levels[l].C[byte];
            start = base_c + (start == 0 ? 0 : byte_levels[l].index.rank(byte, start));
            cur_l = base_c + (cur_l == 0 ? 0 : byte_levels[l].index.rank(byte, cur_l));
            cur_r = base_c + (cur_r == 0 ? 0 : byte_levels[l].index.rank(byte, cur_r));
        }

        size_type rnk_l = (cur_l >= start) ? (cur_l - start) : 0;
        size_type rnk_r = (cur_r >= start) ? (cur_r - start) : 0;
        return {rnk_l, rnk_r - 1};
    }

    // Find first symbol c >= min_c present in [l..r]
    inline int find_first_symbol_ge(int l_byte, size_type l, size_type r, uint8_t min_c) const {
        const auto& lvl = byte_levels[l_byte];
        for (int c = min_c; c < 256; ++c) {
            if (lvl.C[c + 1] - lvl.C[c] == 0) continue;
            size_type count = lvl.index.rank(c, r + 1) - lvl.index.rank(c, l);
            if (count > 0) return c;
        }
        return -1;
    }

    // Helper for range_next_value
    bool range_next_value_helper(int l_byte, size_type l, size_type r, value_type target,
                                 value_type prefix, value_type& result) const {
        if (l > r) return false;

        if (l_byte == k_byte) {
            result = prefix;
            return true;
        }

        int shift = (k_byte - 1 - l_byte) * 8;
        uint8_t target_b = (target >> shift) & 0xFF;
        const auto& lvl = byte_levels[l_byte];

        // 1. Try branch == target_b
        size_type count_tgt = lvl.index.rank(target_b, r + 1) - lvl.index.rank(target_b, l);
        if (count_tgt > 0) {
            size_type next_l = lvl.C[target_b] + lvl.index.rank(target_b, l);
            size_type next_r = next_l + count_tgt - 1;
            value_type next_prefix = (prefix << 8) | target_b;
            if (range_next_value_helper(l_byte + 1, next_l, next_r, target, next_prefix, result)) {
                return true;
            }
        }

        // 2. Try branches > target_b
        if (target_b < 255) {
            int b = find_first_symbol_ge(l_byte, l, r, target_b + 1);
            if (b >= 0) {
                size_type count = lvl.index.rank(b, r + 1) - lvl.index.rank(b, l);
                size_type next_l = lvl.C[b] + lvl.index.rank(b, l);
                size_type next_r = next_l + count - 1;
                value_type next_prefix = (prefix << 8) | b;
                return range_min_helper(l_byte + 1, next_l, next_r, next_prefix, result);
            }
        }

        return false;
    }

    bool range_min_helper(int l_byte, size_type l, size_type r, value_type prefix, value_type& result) const {
        if (l > r) return false;
        if (l_byte == k_byte) {
            result = prefix;
            return true;
        }

        const auto& lvl = byte_levels[l_byte];
        int b = find_first_symbol_ge(l_byte, l, r, 0);
        if (b >= 0) {
            size_type count = lvl.index.rank(b, r + 1) - lvl.index.rank(b, l);
            size_type next_l = lvl.C[b] + lvl.index.rank(b, l);
            size_type next_r = next_l + count - 1;
            value_type next_prefix = (prefix << 8) | b;
            return range_min_helper(l_byte + 1, next_l, next_r, next_prefix, result);
        }
        return false;
    }

    // Range next value: finds smallest symbol >= val in [l..r]
    std::pair<bool, value_type> range_next_value(size_type l, size_type r, value_type val) const {
        if (__builtin_expect(l > r || r >= n, 0)) return {false, 0};
        value_type result = 0;
        bool found = range_next_value_helper(0, l, r, val, 0, result);
        return {found, result};
    }

    // Range minimum query
    std::pair<bool, value_type> range_minimum_query(size_type l, size_type r) const {
        if (__builtin_expect(l > r || r >= n, 0)) return {false, 0};
        value_type result = 0;
        bool found = range_min_helper(0, l, r, 0, result);
        return {found, result};
    }

    // Collect all distinct values in range [l..r]
    void all_values_helper(int l_byte, size_type l, size_type r, value_type prefix,
                           std::vector<value_type>& res) const {
        if (l > r) return;
        if (l_byte == k_byte) {
            res.push_back(prefix);
            return;
        }

        const auto& lvl = byte_levels[l_byte];
        bool is_leaf = (l_byte + 1 == k_byte);

        for (int c = 0; c < 256; ++c) {
            if (lvl.C[c + 1] - lvl.C[c] == 0) continue;
            size_type rank_l = lvl.index.rank(c, l);
            size_type rank_r = lvl.index.rank(c, r + 1);
            size_type count = rank_r - rank_l;
            if (count > 0) {
                value_type next_prefix = (prefix << 8) | c;
                if (is_leaf) {
                    res.push_back(next_prefix);
                } else {
                    size_type next_l = lvl.C[c] + rank_l;
                    size_type next_r = next_l + count - 1;
                    all_values_helper(l_byte + 1, next_l, next_r, next_prefix, res);
                }
            }
        }
    }

    std::vector<value_type> all_values_in_range(size_type l, size_type r) const {
        std::vector<value_type> res;
        if (l > r || r >= n) return res;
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

    std::array<node_type, 2> expand(const node_type&, const sdsl::range_type&) const {
        return {node_type{}, node_type{}};
    }

    std::array<node_type, 2> my_expand(const node_type& v, const sdsl::range_type&,
                                       sdsl::range_type& left_int, sdsl::range_type& right_int,
                                       size_type&) const {
        left_int = {1, 0};
        right_int = {1, 0};
        return expand(v);
    }
};

} // namespace cgd::ring

#endif // CGD_RING_STORAGE_BYTE_WM_HPP
