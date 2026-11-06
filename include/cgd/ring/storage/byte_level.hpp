/*
 * byte_level.hpp
 *
 * Bidirectional Byte Rank Index with 2-level sampling (Superblock/Block)
 * and AVX2 SIMD scanning.
 */

#ifndef CGD_RING_STORAGE_BYTE_LEVEL_HPP
#define CGD_RING_STORAGE_BYTE_LEVEL_HPP

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <immintrin.h>
#include <vector>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC target("avx2,bmi2")
#endif

namespace cgd::ring::detail {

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

    inline uint8_t access(size_t idx) const {
        return data[idx];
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
                __m256i accum0 = _mm256_setzero_si256();
                __m256i accum1 = _mm256_setzero_si256();

                size_t i = 0;
                for (; i + 64 <= scan_len; i += 64) {
                    __m256i chunk0 = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(ptr + i));
                    __m256i chunk1 = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(ptr + i + 32));
                    accum0 = _mm256_sub_epi8(accum0, _mm256_cmpeq_epi8(chunk0, tgt));
                    accum1 = _mm256_sub_epi8(accum1, _mm256_cmpeq_epi8(chunk1, tgt));
                }
                if (i + 32 <= scan_len) {
                    __m256i chunk = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(ptr + i));
                    accum0 = _mm256_sub_epi8(accum0, _mm256_cmpeq_epi8(chunk, tgt));
                    i += 32;
                }
                __m256i accum = _mm256_add_epi8(accum0, accum1);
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
        __m256i accum0 = _mm256_setzero_si256();
        __m256i accum1 = _mm256_setzero_si256();

        size_t i = 0;
        for (; i + 64 <= offset; i += 64) {
            __m256i chunk0 = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(ptr + i));
            __m256i chunk1 = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(ptr + i + 32));
            accum0 = _mm256_sub_epi8(accum0, _mm256_cmpeq_epi8(chunk0, tgt));
            accum1 = _mm256_sub_epi8(accum1, _mm256_cmpeq_epi8(chunk1, tgt));
        }
        if (i + 32 <= offset) {
            __m256i chunk = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(ptr + i));
            accum0 = _mm256_sub_epi8(accum0, _mm256_cmpeq_epi8(chunk, tgt));
            i += 32;
        }
        __m256i accum = _mm256_add_epi8(accum0, accum1);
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
            __m256i chunk = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(&data[pos]));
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

} // namespace cgd::ring::detail

#endif // CGD_RING_STORAGE_BYTE_LEVEL_HPP
