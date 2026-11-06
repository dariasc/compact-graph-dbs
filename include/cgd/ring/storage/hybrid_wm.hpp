/*
 * hybrid_wm.hpp
 *
 * Hybrid Multiary Wavelet Matrix conforming to the SDSL Wavelet Matrix interface
 * used by The Ring index.
 * Employs r = w % 8 binary levels (POPCNT 64-bit words) at the top,
 * followed by k = floor(w / 8) byte levels (AVX2 SIMD 256-ary arrays) at the bottom.
 */

#ifndef CGD_RING_STORAGE_HYBRID_WM_HPP
#define CGD_RING_STORAGE_HYBRID_WM_HPP

#include <cgd/ring/storage/binary_level.hpp>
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
class hybrid_wm {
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

    typedef detail::BitVectorRank binary_level_type;
    typedef ByteLevel byte_level_type;

    size_type n = 0;
    int w = 1;
    int r_bin = 1;
    int k_byte = 0;
    size_type total_levels = 1;
    size_type max_level = 1;
    value_type max_val = 0;

    std::vector<binary_level_type> bin_levels;
    std::vector<byte_level_type> byte_levels;

    hybrid_wm() = default;

    template <class Container>
    explicit hybrid_wm(const Container& input) {
        build(input);
    }

    template <class Container>
    void build(const Container& input) {
        n = input.size();
        if (n == 0) {
            w = 1;
            r_bin = 1;
            k_byte = 0;
            total_levels = max_level = 1;
            max_val = 0;
            return;
        }

        max_val = 0;
        for (size_t i = 0; i < n; ++i) {
            if (static_cast<uint64_t>(input[i]) > max_val) {
                max_val = input[i];
            }
        }

        if (max_val == 0) {
            w = 1;
        } else {
            w = 64 - __builtin_clzll(max_val);
        }

        if (w < 8) {
            r_bin = w;
            k_byte = 0;
        } else {
            r_bin = w % 8;
            k_byte = w / 8;
        }
        total_levels = r_bin + k_byte;
        max_level = total_levels;

        bin_levels.resize(r_bin);
        byte_levels.resize(k_byte);

        std::vector<uint64_t> arr(n);
        for (size_t i = 0; i < n; ++i) arr[i] = input[i];

        // 1. Build Top Binary Levels (if r_bin > 0)
        for (int l = 0; l < r_bin; ++l) {
            int shift = w - 1 - l;
            std::vector<uint8_t> bit_data(n);
            size_t zeros = 0;
            for (size_t i = 0; i < n; ++i) {
                uint8_t bit = (arr[i] >> shift) & 1;
                bit_data[i] = bit;
                if (!bit) zeros++;
            }
            bin_levels[l].build(bit_data);

            std::vector<uint64_t> next_arr(n);
            size_t p0 = 0, p1 = zeros;
            for (size_t i = 0; i < n; ++i) {
                uint8_t bit = bit_data[i];
                if (bit == 0) next_arr[p0++] = arr[i];
                else next_arr[p1++] = arr[i];
            }
            arr = std::move(next_arr);
        }

        // 2. Build Bottom Byte Levels (if k_byte > 0)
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
        for (int l = 0; l < r_bin; ++l) {
            uint32_t bit = (val >> (w - 1 - l)) & 1;
            if (bit == 0) idx = bin_levels[l].rank0(idx);
            else idx = bin_levels[l].zeros_count + bin_levels[l].rank1(idx);
        }
        for (int l = 0; l < k_byte; ++l) {
            uint8_t byte = (val >> ((k_byte - 1 - l) * 8)) & 0xFF;
            idx = byte_levels[l].C[byte] + (idx == 0 ? 0 : byte_levels[l].index.rank(byte, idx));
        }
        return idx;
    }

    // Access operator[]: symbol at 0-indexed position idx
    value_type operator[](size_type idx) const {
        value_type val = 0;
        for (int l = 0; l < r_bin; ++l) {
            uint32_t b = bin_levels[l].access(idx);
            val = (val << 1) | b;
            if (b == 0) {
                idx = bin_levels[l].rank0(idx);
            } else {
                idx = bin_levels[l].zeros_count + bin_levels[l].rank1(idx);
            }
        }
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

        for (int l = 0; l < r_bin; ++l) {
            uint32_t bit = (val >> (w - 1 - l)) & 1;
            if (bit == 0) {
                start = (start == 0) ? 0 : bin_levels[l].rank0(start);
                idx = bin_levels[l].rank0(idx);
            } else {
                start = bin_levels[l].zeros_count + ((start == 0) ? 0 : bin_levels[l].rank1(start));
                idx = bin_levels[l].zeros_count + bin_levels[l].rank1(idx);
            }
            if (idx == start) return 0;
        }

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

        for (int l = r_bin - 1; l >= 0; --l) {
            uint32_t bit = (val >> (w - 1 - l)) & 1;
            if (bit == 0) {
                idx = bin_levels[l].select0(idx);
            } else {
                idx = bin_levels[l].select1(idx - bin_levels[l].zeros_count);
            }
        }
        return idx;
    }

    // Inverse select: returns {rank(pos, c), c} where c = (*this)[pos] in a single downward pass
    inline std::pair<size_type, value_type> inverse_select(size_type pos) const {
        assert(pos < n);
        value_type val = 0;
        size_type cur_pos = pos;
        size_type start = 0;

        for (int l = 0; l < r_bin; ++l) {
            uint32_t bit = (bin_levels[l].bits[cur_pos / 64] >> (cur_pos % 64)) & 1;
            val = (val << 1) | bit;
            if (bit == 0) {
                start = (start == 0) ? 0 : bin_levels[l].rank0(start);
                cur_pos = bin_levels[l].rank0(cur_pos);
            } else {
                start = bin_levels[l].zeros_count + ((start == 0) ? 0 : bin_levels[l].rank1(start));
                cur_pos = bin_levels[l].zeros_count + bin_levels[l].rank1(cur_pos);
            }
        }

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

        for (int l = 0; l < r_bin; ++l) {
            uint32_t bit = (val >> (w - 1 - l)) & 1;
            if (bit == 0) {
                start = (start == 0) ? 0 : bin_levels[l].rank0(start);
                cur_l = (cur_l == 0) ? 0 : bin_levels[l].rank0(cur_l);
                cur_r = (cur_r == 0) ? 0 : bin_levels[l].rank0(cur_r);
            } else {
                start = bin_levels[l].zeros_count + ((start == 0) ? 0 : bin_levels[l].rank1(start));
                cur_l = bin_levels[l].zeros_count + ((cur_l == 0) ? 0 : bin_levels[l].rank1(cur_l));
                cur_r = bin_levels[l].zeros_count + ((cur_r == 0) ? 0 : bin_levels[l].rank1(cur_r));
            }
        }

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

    inline int find_first_symbol_ge(int l_byte, size_type l, size_type r, uint8_t min_c) const {
        const auto& lvl = byte_levels[l_byte];
        for (int c = min_c; c < 256; ++c) {
            if (lvl.C[c + 1] - lvl.C[c] == 0) continue;
            size_type count = lvl.index.rank(c, r + 1) - lvl.index.rank(c, l);
            if (count > 0) return c;
        }
        return -1;
    }

    bool range_next_value_helper(int l, size_type left, size_type right, value_type target,
                                 value_type prefix, value_type& result) const {
        if (left > right) return false;

        if (l < r_bin) {
            int shift = w - 1 - l;
            uint32_t target_bit = (target >> shift) & 1;
            const auto& lvl = bin_levels[l];

            if (target_bit == 0) {
                size_type count0 = lvl.rank0(right + 1) - lvl.rank0(left);
                if (count0 > 0) {
                    size_type next_l = lvl.rank0(left);
                    size_type next_r = next_l + count0 - 1;
                    if (range_next_value_helper(l + 1, next_l, next_r, target, (prefix << 1), result)) {
                        return true;
                    }
                }
                size_type count1 = lvl.rank1(right + 1) - lvl.rank1(left);
                if (count1 > 0) {
                    size_type next_l = lvl.zeros_count + lvl.rank1(left);
                    size_type next_r = next_l + count1 - 1;
                    return range_min_helper(l + 1, next_l, next_r, (prefix << 1) | 1, result);
                }
            } else {
                size_type count1 = lvl.rank1(right + 1) - lvl.rank1(left);
                if (count1 > 0) {
                    size_type next_l = lvl.zeros_count + lvl.rank1(left);
                    size_type next_r = next_l + count1 - 1;
                    return range_next_value_helper(l + 1, next_l, next_r, target, (prefix << 1) | 1, result);
                }
            }
            return false;
        }

        int l_byte = l - r_bin;
        if (l_byte == k_byte) {
            result = prefix;
            return true;
        }

        int shift = (k_byte - 1 - l_byte) * 8;
        uint8_t target_b = (target >> shift) & 0xFF;
        const auto& lvl = byte_levels[l_byte];

        size_type count_tgt = lvl.index.rank(target_b, right + 1) - lvl.index.rank(target_b, left);
        if (count_tgt > 0) {
            size_type next_l = lvl.C[target_b] + lvl.index.rank(target_b, left);
            size_type next_r = next_l + count_tgt - 1;
            value_type next_prefix = (prefix << 8) | target_b;
            if (range_next_value_helper(l + 1, next_l, next_r, target, next_prefix, result)) {
                return true;
            }
        }

        if (target_b < 255) {
            int b = find_first_symbol_ge(l_byte, left, right, target_b + 1);
            if (b >= 0) {
                size_type count = lvl.index.rank(b, right + 1) - lvl.index.rank(b, left);
                size_type next_l = lvl.C[b] + lvl.index.rank(b, left);
                size_type next_r = next_l + count - 1;
                value_type next_prefix = (prefix << 8) | b;
                return range_min_helper(l + 1, next_l, next_r, next_prefix, result);
            }
        }

        return false;
    }

    bool range_min_helper(int l, size_type left, size_type right, value_type prefix, value_type& result) const {
        if (left > right) return false;

        if (l < r_bin) {
            const auto& lvl = bin_levels[l];
            size_type count0 = lvl.rank0(right + 1) - lvl.rank0(left);
            if (count0 > 0) {
                size_type next_l = lvl.rank0(left);
                size_type next_r = next_l + count0 - 1;
                return range_min_helper(l + 1, next_l, next_r, (prefix << 1), result);
            }
            size_type count1 = lvl.rank1(right + 1) - lvl.rank1(left);
            if (count1 > 0) {
                size_type next_l = lvl.zeros_count + lvl.rank1(left);
                size_type next_r = next_l + count1 - 1;
                return range_min_helper(l + 1, next_l, next_r, (prefix << 1) | 1, result);
            }
            return false;
        }

        int l_byte = l - r_bin;
        if (l_byte == k_byte) {
            result = prefix;
            return true;
        }

        const auto& lvl = byte_levels[l_byte];
        int b = find_first_symbol_ge(l_byte, left, right, 0);
        if (b >= 0) {
            size_type count = lvl.index.rank(b, right + 1) - lvl.index.rank(b, left);
            size_type next_l = lvl.C[b] + lvl.index.rank(b, left);
            size_type next_r = next_l + count - 1;
            value_type next_prefix = (prefix << 8) | b;
            return range_min_helper(l + 1, next_l, next_r, next_prefix, result);
        }
        return false;
    }

    std::pair<bool, value_type> range_next_value(size_type l, size_type r, value_type val) const {
        if (__builtin_expect(l > r || r >= n, 0)) return {false, 0};
        value_type result = 0;
        bool found = range_next_value_helper(0, l, r, val, 0, result);
        return {found, result};
    }

    std::pair<bool, value_type> range_minimum_query(size_type l, size_type r) const {
        if (__builtin_expect(l > r || r >= n, 0)) return {false, 0};
        value_type result = 0;
        bool found = range_min_helper(0, l, r, 0, result);
        return {found, result};
    }

    void all_values_helper(int l, size_type left, size_type right, value_type prefix,
                           std::vector<value_type>& res) const {
        if (left > right) return;

        if (l < r_bin) {
            const auto& lvl = bin_levels[l];
            bool is_leaf = (l + 1 == total_levels);

            size_type rank0_l = lvl.rank0(left);
            size_type rank0_r = lvl.rank0(right + 1);
            size_type count0 = rank0_r - rank0_l;
            if (count0 > 0) {
                value_type next_prefix = (prefix << 1);
                if (is_leaf) {
                    res.push_back(next_prefix);
                } else {
                    size_type next_l = rank0_l;
                    size_type next_r = next_l + count0 - 1;
                    all_values_helper(l + 1, next_l, next_r, next_prefix, res);
                }
            }

            size_type rank1_l = lvl.rank1(left);
            size_type rank1_r = lvl.rank1(right + 1);
            size_type count1 = rank1_r - rank1_l;
            if (count1 > 0) {
                value_type next_prefix = (prefix << 1) | 1;
                if (is_leaf) {
                    res.push_back(next_prefix);
                } else {
                    size_type next_l = lvl.zeros_count + rank1_l;
                    size_type next_r = next_l + count1 - 1;
                    all_values_helper(l + 1, next_l, next_r, next_prefix, res);
                }
            }
            return;
        }

        int l_byte = l - r_bin;
        if (l_byte == k_byte) {
            res.push_back(prefix);
            return;
        }

        const auto& lvl = byte_levels[l_byte];
        bool is_leaf = (l + 1 == total_levels);

        for (int c = 0; c < 256; ++c) {
            if (lvl.C[c + 1] - lvl.C[c] == 0) continue;
            size_type rank_l = lvl.index.rank(c, left);
            size_type rank_r = lvl.index.rank(c, right + 1);
            size_type count = rank_r - rank_l;
            if (count > 0) {
                value_type next_prefix = (prefix << 8) | c;
                if (is_leaf) {
                    res.push_back(next_prefix);
                } else {
                    size_type next_l = lvl.C[c] + rank_l;
                    size_type next_r = next_l + count - 1;
                    all_values_helper(l + 1, next_l, next_r, next_prefix, res);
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
        written_bytes += sdsl::write_member(r_bin, out, child, "r_bin");
        written_bytes += sdsl::write_member(k_byte, out, child, "k_byte");
        written_bytes += sdsl::write_member(max_val, out, child, "max_val");

        for (int l = 0; l < r_bin; ++l) {
            written_bytes += sdsl::write_member(bin_levels[l].n, out, child, "bin_n");
            written_bytes += sdsl::write_member(bin_levels[l].zeros_count, out, child, "bin_zeros");
            written_bytes += write_vec(bin_levels[l].bits, out, child, "bin_bits");
            written_bytes += write_vec(bin_levels[l].superblocks, out, child, "bin_superblocks");
        }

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
        sdsl::read_member(r_bin, in);
        sdsl::read_member(k_byte, in);
        sdsl::read_member(max_val, in);
        total_levels = r_bin + k_byte;
        max_level = total_levels;

        bin_levels.resize(r_bin);
        for (int l = 0; l < r_bin; ++l) {
            sdsl::read_member(bin_levels[l].n, in);
            sdsl::read_member(bin_levels[l].zeros_count, in);
            read_vec(bin_levels[l].bits, in);
            read_vec(bin_levels[l].superblocks, in);
        }

        byte_levels.resize(k_byte);
        for (int l = 0; l < k_byte; ++l) {
            sdsl::read_member(byte_levels[l].index.n, in);
            read_vec(byte_levels[l].index.data, in);
            read_vec(byte_levels[l].C, in);
            read_vec(byte_levels[l].index.superblocks, in);
            read_vec(byte_levels[l].index.blocks, in);
        }
    }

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

#endif // CGD_RING_STORAGE_HYBRID_WM_HPP
