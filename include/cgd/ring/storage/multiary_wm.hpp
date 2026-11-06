/*
 * multiary_wm.hpp
 *
 * Multiary (Hybrid Byte-at-a-Time) Wavelet Matrix conforming to the SDSL
 * Wavelet Matrix interface used by The Ring index.
 */

#ifndef CGD_RING_STORAGE_MULTIARY_WM_HPP
#define CGD_RING_STORAGE_MULTIARY_WM_HPP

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

namespace detail {

// -------------------------------------------------------------
// Component 1: Binary BitVector Rank Support (POPCNT-based)
// -------------------------------------------------------------
class BitVectorRank {
public:
    size_t n = 0;
    std::vector<uint64_t> bits;
    std::vector<uint64_t> superblocks; // 512 bits per superblock
    size_t zeros_count = 0;

    void build(const std::vector<uint8_t>& bit_data) {
        n = bit_data.size();
        size_t num_words = (n + 63) / 64;
        bits.assign(num_words, 0);
        size_t z = 0;
        for (size_t i = 0; i < n; ++i) {
            if (bit_data[i]) {
                bits[i / 64] |= (1ULL << (i % 64));
            } else {
                z++;
            }
        }
        zeros_count = z;

        size_t num_sb = (num_words + 7) / 8;
        superblocks.resize(num_sb + 1, 0);
        uint64_t cur = 0;
        for (size_t sb = 0; sb < num_sb; ++sb) {
            superblocks[sb] = cur;
            for (size_t w = sb * 8; w < std::min((sb + 1) * 8, num_words); ++w) {
                cur += _mm_popcnt_u64(bits[w]);
            }
        }
        superblocks[num_sb] = cur;
    }

    inline uint64_t rank1(size_t idx) const {
        if (__builtin_expect(idx == 0, 0)) return 0;
        if (__builtin_expect(idx > n, 0)) idx = n;
        size_t sb_idx = idx / 512;
        uint64_t res = superblocks[sb_idx];
        size_t word_start = sb_idx * 8;
        size_t target_word = idx / 64;
        for (size_t w = word_start; w < target_word; ++w) {
            res += _mm_popcnt_u64(bits[w]);
        }
        size_t rem = idx % 64;
        if (rem > 0) {
            res += _mm_popcnt_u64(bits[target_word] & ((1ULL << rem) - 1));
        }
        return res;
    }

    inline uint64_t rank0(size_t idx) const {
        return idx - rank1(idx);
    }

    inline bool get_bit(size_t idx) const {
        return (bits[idx / 64] >> (idx % 64)) & 1ULL;
    }

    inline size_t select1(size_t k) const {
        size_t low = 0, high = superblocks.size() - 1;
        size_t sb = 0;
        while (low <= high) {
            size_t mid = low + (high - low) / 2;
            if (superblocks[mid] <= k) {
                sb = mid;
                low = mid + 1;
            } else {
                if (mid == 0) break;
                high = mid - 1;
            }
        }

        uint64_t cur = superblocks[sb];
        size_t num_words = bits.size();
        for (size_t w = sb * 8; w < std::min((sb + 1) * 8, num_words); ++w) {
            uint64_t pop = _mm_popcnt_u64(bits[w]);
            if (cur + pop > k) {
                uint64_t rem = k - cur;
                uint64_t bit_mask = _pdep_u64(1ULL << rem, bits[w]);
                return w * 64 + __builtin_ctzll(bit_mask);
            }
            cur += pop;
        }
        return n;
    }

    inline size_t select0(size_t k) const {
        size_t low = 0, high = superblocks.size() - 1;
        size_t sb = 0;
        while (low <= high) {
            size_t mid = low + (high - low) / 2;
            size_t zeros_mid = mid * 512 - superblocks[mid];
            if (zeros_mid <= k) {
                sb = mid;
                low = mid + 1;
            } else {
                if (mid == 0) break;
                high = mid - 1;
            }
        }

        uint64_t cur = sb * 512 - superblocks[sb];
        size_t num_words = bits.size();
        for (size_t w = sb * 8; w < std::min((sb + 1) * 8, num_words); ++w) {
            uint64_t val = (w == num_words - 1 && (n % 64 != 0)) ? (bits[w] | (~0ULL << (n % 64))) : bits[w];
            uint64_t word_zeros = 64 - _mm_popcnt_u64(val);
            if (cur + word_zeros > k) {
                uint64_t rem = k - cur;
                uint64_t not_bits = ~val;
                uint64_t bit_mask = _pdep_u64(1ULL << rem, not_bits);
                return w * 64 + __builtin_ctzll(bit_mask);
            }
            cur += word_zeros;
        }
        return n;
    }

    size_t space_bytes() const {
        return bits.size() * sizeof(uint64_t) + superblocks.size() * sizeof(uint64_t);
    }
};

// -------------------------------------------------------------
// Component 2: Bidirectional Byte Rank Index
// -------------------------------------------------------------
template <size_t B_SIZE = 2048, size_t S_SIZE = 65536>
class BidirectionalByteRank {
public:
    struct Superblock { uint32_t count[256]; };
    struct Block { uint16_t count[256]; };

    size_t n = 0;
    std::vector<uint8_t> data;
    std::vector<Superblock> superblocks;
    std::vector<Block> blocks;

    void build(const std::vector<uint8_t>& input) {
        n = input.size();
        data = input;
        data.resize(n + 64, 0);

        size_t num_sb = (n + S_SIZE - 1) / S_SIZE;
        size_t num_b = (n + B_SIZE - 1) / B_SIZE;
        superblocks.resize(num_sb + 2);
        blocks.resize(num_b + 2);

        std::vector<uint32_t> running(256, 0);
        std::vector<uint32_t> sb_start(256, 0);

        for (size_t i = 0; i < n; ++i) {
            if (i % S_SIZE == 0) {
                size_t sb_idx = i / S_SIZE;
                for (int c = 0; c < 256; ++c) {
                    superblocks[sb_idx].count[c] = running[c];
                    sb_start[c] = running[c];
                }
            }
            if (i % B_SIZE == 0) {
                size_t b_idx = i / B_SIZE;
                for (int c = 0; c < 256; ++c) {
                    blocks[b_idx].count[c] = static_cast<uint16_t>(running[c] - sb_start[c]);
                }
            }
            running[data[i]]++;
        }
        for (int c = 0; c < 256; ++c) superblocks[num_sb].count[c] = running[c];
        size_t final_b = (n + B_SIZE - 1) / B_SIZE;
        for (int c = 0; c < 256; ++c) {
            blocks[final_b].count[c] = static_cast<uint16_t>(running[c] - superblocks[final_b * B_SIZE / S_SIZE].count[c]);
        }
    }

    inline uint32_t rank(uint8_t c, size_t idx) const {
        if (__builtin_expect(idx == 0, 0)) return 0;
        if (__builtin_expect(idx > n, 0)) idx = n;

        size_t b_idx = idx / B_SIZE;
        size_t block_start = b_idx * B_SIZE;
        size_t offset = idx - block_start;

        __m256i tgt = _mm256_set1_epi8(c);

        if constexpr (B_SIZE >= 2048) {
            if (offset > B_SIZE / 2 && (b_idx + 1) * B_SIZE <= n) {
                // Backward scan for B >= 2048
                size_t next_b = b_idx + 1;
                size_t next_pos = next_b * B_SIZE;
                size_t next_sb = next_pos / S_SIZE;
                uint32_t total = superblocks[next_sb].count[c] + blocks[next_b].count[c];

                size_t scan_len = next_pos - idx;
                const uint8_t* ptr = data.data() + idx;
                __m256i accum = _mm256_setzero_si256();

                size_t i = 0;
                for (; i + 32 <= scan_len; i += 32) {
                    __m256i chunk = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(ptr + i));
                    accum = _mm256_sub_epi8(accum, _mm256_cmpeq_epi8(chunk, tgt));
                }
                __m256i zero = _mm256_setzero_si256();
                __m256i sums = _mm256_sad_epu8(accum, zero);
                uint32_t diff = _mm256_extract_epi64(sums, 0) + _mm256_extract_epi64(sums, 1) +
                                _mm256_extract_epi64(sums, 2) + _mm256_extract_epi64(sums, 3);

                if (i < scan_len) {
                    size_t rem = scan_len - i;
                    __m256i chunk = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(ptr + i));
                    uint32_t mask = _mm256_movemask_epi8(_mm256_cmpeq_epi8(chunk, tgt));
                    diff += _mm_popcnt_u32(mask & ((1U << rem) - 1));
                }
                return total - diff;
            }
        }

        // Forward scan (default and for offset <= B/2)
        size_t sb_idx = idx / S_SIZE;
        uint32_t total = superblocks[sb_idx].count[c] + blocks[b_idx].count[c];
        const uint8_t* ptr = data.data() + block_start;
        __m256i accum = _mm256_setzero_si256();

        size_t i = 0;
        for (; i + 32 <= offset; i += 32) {
            __m256i chunk = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(ptr + i));
            accum = _mm256_sub_epi8(accum, _mm256_cmpeq_epi8(chunk, tgt));
        }
        __m256i zero = _mm256_setzero_si256();
        __m256i sums = _mm256_sad_epu8(accum, zero);
        total += _mm256_extract_epi64(sums, 0) + _mm256_extract_epi64(sums, 1) +
                 _mm256_extract_epi64(sums, 2) + _mm256_extract_epi64(sums, 3);

        if (i < offset) {
            size_t rem = offset - i;
            __m256i chunk = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(ptr + i));
            uint32_t mask = _mm256_movemask_epi8(_mm256_cmpeq_epi8(chunk, tgt));
            total += _mm_popcnt_u32(mask & ((1U << rem) - 1));
        }
        return total;
    }

    inline size_t select(uint8_t c, size_t k) const {
        size_t num_sb = (n + S_SIZE - 1) / S_SIZE;
        size_t low_sb = 0, high_sb = num_sb;
        size_t sb = 0;
        while (low_sb <= high_sb) {
            size_t mid = low_sb + (high_sb - low_sb) / 2;
            if (superblocks[mid].count[c] <= k) {
                sb = mid;
                low_sb = mid + 1;
            } else {
                if (mid == 0) break;
                high_sb = mid - 1;
            }
        }

        size_t start_b = sb * (S_SIZE / B_SIZE);
        size_t num_b = (n + B_SIZE - 1) / B_SIZE;
        size_t end_b = std::min((sb + 1) * (S_SIZE / B_SIZE), num_b);

        size_t low_b = start_b, high_b = end_b;
        size_t b = start_b;
        while (low_b <= high_b) {
            size_t mid = low_b + (high_b - low_b) / 2;
            uint32_t count_mid = superblocks[sb].count[c] + blocks[mid].count[c];
            if (count_mid <= k) {
                b = mid;
                low_b = mid + 1;
            } else {
                if (mid == 0) break;
                high_b = mid - 1;
            }
        }

        uint32_t cur = superblocks[sb].count[c] + blocks[b].count[c];
        uint32_t rem = k - cur;

        size_t pos = b * B_SIZE;
        size_t limit = std::min(pos + B_SIZE, n);

        __m256i tgt = _mm256_set1_epi8(c);
        while (pos + 32 <= limit) {
            __m256i chunk = _mm256_loadu_si256((const __m256i*)&data[pos]);
            __m256i eq = _mm256_cmpeq_epi8(chunk, tgt);
            uint32_t mask = _mm256_movemask_epi8(eq);
            uint32_t pop = _mm_popcnt_u32(mask);
            if (rem < pop) {
                uint32_t bit_mask = _pdep_u32(1U << rem, mask);
                return pos + __builtin_ctz(bit_mask);
            }
            rem -= pop;
            pos += 32;
        }

        while (pos < limit) {
            if (data[pos] == c) {
                if (rem == 0) return pos;
                rem--;
            }
            pos++;
        }
        return n;
    }

    size_t space_bytes() const {
        return data.size() + superblocks.size() * sizeof(Superblock) + blocks.size() * sizeof(Block);
    }
};

} // namespace detail

// -------------------------------------------------------------
// Multiary Wavelet Matrix Class (SDSL wm_int compatible interface)
// -------------------------------------------------------------
template <size_t B_SIZE = 2048>
class multiary_wm {
public:
    static constexpr bool is_multiary = true;
    typedef uint64_t value_type;
    typedef uint64_t size_type;

    struct node_type {
        size_type offset = 0;
        size_type size = 0;
        size_type level = 0;
        value_type sym = 0;
    };

    struct ByteLevel {
        detail::BidirectionalByteRank<B_SIZE> index;
        std::vector<uint64_t> C; // size 257
        size_t bytes() const { return index.space_bytes() + C.size() * sizeof(uint64_t); }
    };

    size_type n = 0;
    int w = 0;           // total bit width
    int r_bin = 0;       // top binary levels (w % 8)
    int k_byte = 0;      // bottom byte levels (w / 8)
    int total_levels = 0;
    size_type max_level = 0; // alias for SDSL compatibility
    value_type max_val = 0;

    std::vector<detail::BitVectorRank> bin_levels;
    std::vector<ByteLevel> byte_levels;

    multiary_wm() = default;

    template <class Container>
    explicit multiary_wm(const Container& input) {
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

    // Access operator
    inline value_type operator[](size_type idx) const {
        assert(idx < n);
        value_type val = 0;
        for (int l = 0; l < r_bin; ++l) {
            bool bit = bin_levels[l].get_bit(idx);
            val = (val << 1) | (bit ? 1 : 0);
            if (l + 1 < r_bin || k_byte > 0) {
                if (!bit) {
                    idx = bin_levels[l].rank0(idx);
                } else {
                    idx = bin_levels[l].zeros_count + bin_levels[l].rank1(idx);
                }
            }
        }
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
        if (__builtin_expect(left > right || val > max_val, 0)) return {1, 0};
        if (__builtin_expect(right >= n, 0)) right = n - 1;

        size_type cur_l = left;
        size_type cur_r = right + 1;
        size_type start = 0;

        for (int l = 0; l < r_bin; ++l) {
            uint32_t bit = (val >> (w - 1 - l)) & 1;
            if (bit == 0) {
                start = (start == 0) ? 0 : bin_levels[l].rank0(start);
                cur_l = bin_levels[l].rank0(cur_l);
                cur_r = bin_levels[l].rank0(cur_r);
            } else {
                start = bin_levels[l].zeros_count + ((start == 0) ? 0 : bin_levels[l].rank1(start));
                cur_l = bin_levels[l].zeros_count + bin_levels[l].rank1(cur_l);
                cur_r = bin_levels[l].zeros_count + bin_levels[l].rank1(cur_r);
            }
        }

        for (int l = 0; l < k_byte; ++l) {
            uint8_t byte = (val >> ((k_byte - 1 - l) * 8)) & 0xFF;
            uint64_t base_c = byte_levels[l].C[byte];
            start = base_c + (start == 0 ? 0 : byte_levels[l].index.rank(byte, start));
            cur_l = base_c + (cur_l == 0 ? 0 : byte_levels[l].index.rank(byte, cur_l));
            cur_r = base_c + (cur_r == 0 ? 0 : byte_levels[l].index.rank(byte, cur_r));
        }

        size_type r_l = (cur_l >= start) ? (cur_l - start) : 0;
        size_type r_r = (cur_r >= start) ? (cur_r - start) : 0;
        return {r_l, r_r - 1};
    }

    inline std::pair<uint8_t, std::pair<size_type, size_type>> find_first_symbol_ge(
        int l_byte, size_type l, size_type r, uint32_t min_target) const {
        if (min_target > 255) return {255, {0, 0}};

        if (r - l < 64) {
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

        for (uint32_t cand = min_target; cand < 256; ++cand) {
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

        for (int d = 0; d < r_bin; ++d) {
            size_type z_l = bin_levels[d].rank0(l);
            size_type z_r = bin_levels[d].rank0(r + 1);
            if (z_r > z_l) {
                res = (res << 1);
                l = z_l;
                r = z_r - 1;
            } else {
                res = (res << 1) | 1;
                size_type o_l = l - z_l;
                size_type o_r = r + 1 - z_r;
                l = bin_levels[d].zeros_count + o_l;
                r = bin_levels[d].zeros_count + o_r - 1;
            }
        }

        for (int d = 0; d < k_byte; ++d) {
            auto [min_b, ranks] = find_first_symbol_ge(d, l, r, 0);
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

        for (; d < r_bin; ++d) {
            size_type z_l = bin_levels[d].rank0(l);
            size_type z_r = bin_levels[d].rank0(r + 1);
            if (z_r > z_l) {
                res = (res << 1);
                l = z_l;
                r = z_r - 1;
            } else {
                res = (res << 1) | 1;
                size_type o_l = l - z_l;
                size_type o_r = r + 1 - z_r;
                l = bin_levels[d].zeros_count + o_l;
                r = bin_levels[d].zeros_count + o_r - 1;
            }
        }

        for (int l_byte = d - r_bin; l_byte < k_byte; ++l_byte) {
            auto [min_b, ranks] = find_first_symbol_ge(l_byte, l, r, 0);
            res = (res << 8) | min_b;
            l = byte_levels[l_byte].C[min_b] + ranks.first;
            r = byte_levels[l_byte].C[min_b] + ranks.second - 1;
        }
        return res;
    }

    value_type range_next_value_helper(int d, value_type x, size_type l, size_type r, value_type prefix) const {
        if (l > r) return 0;
        if (d == total_levels) return prefix;

        if (d < r_bin) {
            uint32_t bit = (x >> (w - 1 - d)) & 1;
            size_type z_l = bin_levels[d].rank0(l);
            size_type z_r = bin_levels[d].rank0(r + 1);
            size_type count0 = z_r - z_l;
            size_type o_l = l - z_l;
            size_type o_r = r + 1 - z_r;
            size_type count1 = o_r - o_l;

            if (bit == 0) {
                if (count0 > 0) {
                    value_type ans = range_next_value_helper(d + 1, x, z_l, z_r - 1, (prefix << 1));
                    if (ans != 0) return ans;
                }
                if (count1 > 0) {
                    size_type next_l = bin_levels[d].zeros_count + o_l;
                    size_type next_r = bin_levels[d].zeros_count + o_r - 1;
                    return range_min_from_level(d + 1, next_l, next_r, (prefix << 1) | 1);
                }
                return 0;
            } else {
                if (count1 > 0) {
                    size_type next_l = bin_levels[d].zeros_count + o_l;
                    size_type next_r = bin_levels[d].zeros_count + o_r - 1;
                    return range_next_value_helper(d + 1, x, next_l, next_r, (prefix << 1) | 1);
                }
                return 0;
            }
        } else {
            int l_byte = d - r_bin;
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
    }

    void all_values_helper(int d, size_type l, size_type r, value_type prefix, std::vector<value_type>& out) const {
        if (l > r) return;
        if (d == total_levels) {
            out.push_back(prefix);
            return;
        }
        if (d < r_bin) {
            size_type z_l = bin_levels[d].rank0(l);
            size_type z_r = bin_levels[d].rank0(r + 1);
            if (z_r > z_l) {
                all_values_helper(d + 1, z_l, z_r - 1, (prefix << 1), out);
            }
            size_type o_l = l - z_l;
            size_type o_r = r + 1 - z_r;
            if (o_r > o_l) {
                all_values_helper(d + 1, bin_levels[d].zeros_count + o_l,
                                  bin_levels[d].zeros_count + o_r - 1, (prefix << 1) | 1, out);
            }
        } else {
            int l_byte = d - r_bin;
            uint64_t present[4] = {0, 0, 0, 0};
            const uint8_t* ptr = byte_levels[l_byte].index.data.data();
            for (size_type i = l; i <= r; ++i) {
                uint8_t b = ptr[i];
                present[b / 64] |= (1ULL << (b % 64));
            }
            if (d + 1 == total_levels) {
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
                    mask &= mask - 1;
                    size_type r_l = byte_levels[l_byte].index.rank(b, l);
                    size_type r_r = byte_levels[l_byte].index.rank(b, r + 1);
                    all_values_helper(d + 1, byte_levels[l_byte].C[b] + r_l,
                                      byte_levels[l_byte].C[b] + r_r - 1,
                                      (prefix << 8) | b, out);
                }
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

    template <class T>
    static size_t write_vec(const std::vector<T>& vec, std::ostream& out, sdsl::structure_tree_node* v = nullptr, const std::string& name = "") {
        size_t written_bytes = 0;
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

    // Structure tree serialization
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

#endif // CGD_RING_STORAGE_MULTIARY_WM_HPP
