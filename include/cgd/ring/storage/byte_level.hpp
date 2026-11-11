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

    inline uint32_t block_count(size_t b_idx, uint8_t c) const {
        size_t sb_idx = (b_idx * B_SIZE) / S_SIZE;
        return superblocks[sb_idx].count[c] + blocks[b_idx].count[c];
    }

    inline uint32_t count_in_slice(size_t l, size_t r, uint8_t c) const {
        if (__builtin_expect(l > r, 0)) return 0;
        size_t len = r - l + 1;
        const uint8_t* ptr = data.data() + l;
        __m256i tgt = _mm256_set1_epi8(static_cast<char>(c));

        if (len <= 32) {
            __m256i chunk = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(ptr));
            uint32_t mask = _mm256_movemask_epi8(_mm256_cmpeq_epi8(chunk, tgt));
            uint32_t valid_mask = (len == 32) ? 0xFFFFFFFFU : ((1U << len) - 1);
            return _mm_popcnt_u32(mask & valid_mask);
        } else if (len <= 64) {
            __m256i c0 = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(ptr));
            __m256i c1 = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(ptr + 32));
            uint32_t m0 = _mm256_movemask_epi8(_mm256_cmpeq_epi8(c0, tgt));
            uint32_t m1 = _mm256_movemask_epi8(_mm256_cmpeq_epi8(c1, tgt));
            size_t rem = len - 32;
            uint32_t valid_m1 = (rem == 32) ? 0xFFFFFFFFU : ((1U << rem) - 1);
            return _mm_popcnt_u32(m0) + _mm_popcnt_u32(m1 & valid_m1);
        } else {
            __m256i accum0 = _mm256_setzero_si256();
            __m256i accum1 = _mm256_setzero_si256();
            size_t i = 0;
            for (; i + 64 <= len; i += 64) {
                __m256i chunk0 = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(ptr + i));
                __m256i chunk1 = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(ptr + i + 32));
                accum0 = _mm256_sub_epi8(accum0, _mm256_cmpeq_epi8(chunk0, tgt));
                accum1 = _mm256_sub_epi8(accum1, _mm256_cmpeq_epi8(chunk1, tgt));
            }
            if (i + 32 <= len) {
                __m256i chunk = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(ptr + i));
                accum0 = _mm256_sub_epi8(accum0, _mm256_cmpeq_epi8(chunk, tgt));
                i += 32;
            }
            __m256i accum = _mm256_add_epi8(accum0, accum1);
            __m256i sums = _mm256_sad_epu8(accum, _mm256_setzero_si256());
            uint32_t total = _mm256_extract_epi64(sums, 0) + _mm256_extract_epi64(sums, 1) +
                             _mm256_extract_epi64(sums, 2) + _mm256_extract_epi64(sums, 3);
            if (i < len) {
                size_t rem = len - i;
                __m256i chunk = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(ptr + i));
                uint32_t mask = _mm256_movemask_epi8(_mm256_cmpeq_epi8(chunk, tgt));
                total += _mm_popcnt_u32(mask & ((1U << rem) - 1));
            }
            return total;
        }
    }

    inline std::pair<size_t, size_t> rank_pair(uint8_t c, size_t l, size_t r_plus_1) const {
        size_t rl = rank(c, l);
        if (__builtin_expect(l >= r_plus_1, 0)) {
            return {rl, rl};
        }
        size_t bl = l / B_SIZE;
        size_t br = (r_plus_1 - 1) / B_SIZE;
        if (bl == br || (r_plus_1 - l) <= 128) {
            size_t count = count_in_slice(l, r_plus_1 - 1, c);
            return {rl, rl + count};
        }
        return {rl, rank(c, r_plus_1)};
    }

    inline uint32_t simd_scan_min_ge(size_t l, size_t r, uint8_t min_target) const {
        if (__builtin_expect(l > r, 0)) return 256;
        size_t len = r - l + 1;
        const uint8_t* ptr = data.data() + l;

        const __m256i tgt_vec = _mm256_set1_epi8(static_cast<char>(min_target));
        const __m256i all_ff  = _mm256_set1_epi8(static_cast<char>(0xFF));

        if (len <= 32) {
            const __m256i indices = _mm256_setr_epi8(
                0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15,
                16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31
            );
            __m256i chunk = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(ptr));
            __m256i in_range = _mm256_cmpgt_epi8(_mm256_set1_epi8(static_cast<char>(len)), indices);

            __m256i eq_tgt = _mm256_and_si256(in_range, _mm256_cmpeq_epi8(chunk, tgt_vec));
            if (!_mm256_testz_si256(eq_tgt, eq_tgt)) return min_target;

            __m256i ge = _mm256_cmpeq_epi8(_mm256_max_epu8(chunk, tgt_vec), chunk);
            __m256i valid = _mm256_and_si256(in_range, ge);
            __m256i filtered = _mm256_blendv_epi8(all_ff, chunk, valid);

            __m128i m128 = _mm_min_epu8(_mm256_castsi256_si128(filtered), _mm256_extracti128_si256(filtered, 1));
            m128 = _mm_min_epu8(m128, _mm_srli_si128(m128, 8));
            m128 = _mm_min_epu8(m128, _mm_srli_si128(m128, 4));
            m128 = _mm_min_epu8(m128, _mm_srli_si128(m128, 2));
            m128 = _mm_min_epu8(m128, _mm_srli_si128(m128, 1));
            uint8_t mb = static_cast<uint8_t>(_mm_extract_epi8(m128, 0));

            if (mb < 255) return mb;
            if (std::memchr(ptr, 255, len) != nullptr) return 255;
            return 256;
        }

        if (len <= 64) {
            __m256i c0 = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(ptr));
            __m256i c1 = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(ptr + 32));
            __m256i eq0 = _mm256_cmpeq_epi8(c0, tgt_vec);
            __m256i eq1 = _mm256_cmpeq_epi8(c1, tgt_vec);
            uint32_t m0 = _mm256_movemask_epi8(eq0);
            size_t rem = len - 32;
            uint32_t valid_m1 = (rem == 32) ? 0xFFFFFFFFU : ((1U << rem) - 1);
            uint32_t m1 = _mm256_movemask_epi8(eq1) & valid_m1;
            if ((m0 | m1) != 0) return min_target;

            __m256i ge0 = _mm256_cmpeq_epi8(_mm256_max_epu8(c0, tgt_vec), c0);
            __m256i ge1 = _mm256_cmpeq_epi8(_mm256_max_epu8(c1, tgt_vec), c1);
            __m256i fil0 = _mm256_blendv_epi8(all_ff, c0, ge0);

            const __m256i indices = _mm256_setr_epi8(
                0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15,
                16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31
            );
            __m256i in_range1 = _mm256_cmpgt_epi8(_mm256_set1_epi8(static_cast<char>(rem)), indices);
            __m256i fil1 = _mm256_blendv_epi8(all_ff, c1, _mm256_and_si256(ge1, in_range1));

            __m256i combined = _mm256_min_epu8(fil0, fil1);
            __m128i m128 = _mm_min_epu8(_mm256_castsi256_si128(combined), _mm256_extracti128_si256(combined, 1));
            m128 = _mm_min_epu8(m128, _mm_srli_si128(m128, 8));
            m128 = _mm_min_epu8(m128, _mm_srli_si128(m128, 4));
            m128 = _mm_min_epu8(m128, _mm_srli_si128(m128, 2));
            m128 = _mm_min_epu8(m128, _mm_srli_si128(m128, 1));
            uint8_t mb = static_cast<uint8_t>(_mm_extract_epi8(m128, 0));

            if (mb < 255) return mb;
            if (std::memchr(ptr, 255, len) != nullptr) return 255;
            return 256;
        }

        if (len <= 512) {
            __m256i min_acc0 = all_ff;
            __m256i min_acc1 = all_ff;
            __m256i min_acc2 = all_ff;
            __m256i min_acc3 = all_ff;

            size_t i = 0;
            for (; i + 128 <= len; i += 128) {
                __m256i c0 = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(ptr + i));
                __m256i c1 = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(ptr + i + 32));
                __m256i c2 = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(ptr + i + 64));
                __m256i c3 = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(ptr + i + 96));

                __m256i ge0 = _mm256_cmpeq_epi8(_mm256_max_epu8(c0, tgt_vec), c0);
                __m256i ge1 = _mm256_cmpeq_epi8(_mm256_max_epu8(c1, tgt_vec), c1);
                __m256i ge2 = _mm256_cmpeq_epi8(_mm256_max_epu8(c2, tgt_vec), c2);
                __m256i ge3 = _mm256_cmpeq_epi8(_mm256_max_epu8(c3, tgt_vec), c3);

                min_acc0 = _mm256_min_epu8(min_acc0, _mm256_blendv_epi8(all_ff, c0, ge0));
                min_acc1 = _mm256_min_epu8(min_acc1, _mm256_blendv_epi8(all_ff, c1, ge1));
                min_acc2 = _mm256_min_epu8(min_acc2, _mm256_blendv_epi8(all_ff, c2, ge2));
                min_acc3 = _mm256_min_epu8(min_acc3, _mm256_blendv_epi8(all_ff, c3, ge3));
            }

            for (; i + 32 <= len; i += 32) {
                __m256i c0 = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(ptr + i));
                __m256i ge0 = _mm256_cmpeq_epi8(_mm256_max_epu8(c0, tgt_vec), c0);
                min_acc0 = _mm256_min_epu8(min_acc0, _mm256_blendv_epi8(all_ff, c0, ge0));
            }

            __m256i min_acc = _mm256_min_epu8(_mm256_min_epu8(min_acc0, min_acc1),
                                              _mm256_min_epu8(min_acc2, min_acc3));

            if (i < len) {
                __m256i chunk = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(ptr + len - 32));
                __m256i ge = _mm256_cmpeq_epi8(_mm256_max_epu8(chunk, tgt_vec), chunk);
                __m256i filtered = _mm256_blendv_epi8(all_ff, chunk, ge);
                min_acc = _mm256_min_epu8(min_acc, filtered);
            }

            __m128i m128 = _mm_min_epu8(_mm256_castsi256_si128(min_acc), _mm256_extracti128_si256(min_acc, 1));
            m128 = _mm_min_epu8(m128, _mm_srli_si128(m128, 8));
            m128 = _mm_min_epu8(m128, _mm_srli_si128(m128, 4));
            m128 = _mm_min_epu8(m128, _mm_srli_si128(m128, 2));
            m128 = _mm_min_epu8(m128, _mm_srli_si128(m128, 1));
            uint8_t mb = static_cast<uint8_t>(_mm_extract_epi8(m128, 0));

            if (mb < 255) return mb;
            if (std::memchr(ptr, 255, len) != nullptr) return 255;
            return 256;
        }

        // Wide intervals (len > 512): early testz exit every 64 bytes
        __m256i min_acc0 = all_ff;
        __m256i min_acc1 = all_ff;

        size_t i = 0;
        for (; i + 64 <= len; i += 64) {
            __m256i chunk0 = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(ptr + i));
            __m256i chunk1 = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(ptr + i + 32));

            __m256i eq_tgt = _mm256_or_si256(_mm256_cmpeq_epi8(chunk0, tgt_vec),
                                             _mm256_cmpeq_epi8(chunk1, tgt_vec));
            if (!_mm256_testz_si256(eq_tgt, eq_tgt)) return min_target;

            __m256i ge0 = _mm256_cmpeq_epi8(_mm256_max_epu8(chunk0, tgt_vec), chunk0);
            __m256i ge1 = _mm256_cmpeq_epi8(_mm256_max_epu8(chunk1, tgt_vec), chunk1);

            min_acc0 = _mm256_min_epu8(min_acc0, _mm256_blendv_epi8(all_ff, chunk0, ge0));
            min_acc1 = _mm256_min_epu8(min_acc1, _mm256_blendv_epi8(all_ff, chunk1, ge1));
        }

        if (i + 32 <= len) {
            __m256i chunk0 = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(ptr + i));
            __m256i eq_tgt = _mm256_cmpeq_epi8(chunk0, tgt_vec);
            if (!_mm256_testz_si256(eq_tgt, eq_tgt)) return min_target;

            __m256i ge0 = _mm256_cmpeq_epi8(_mm256_max_epu8(chunk0, tgt_vec), chunk0);
            min_acc0 = _mm256_min_epu8(min_acc0, _mm256_blendv_epi8(all_ff, chunk0, ge0));
            i += 32;
        }

        __m256i min_acc = _mm256_min_epu8(min_acc0, min_acc1);

        if (i < len) {
            __m256i chunk = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(ptr + len - 32));
            __m256i eq_tgt = _mm256_cmpeq_epi8(chunk, tgt_vec);
            if (!_mm256_testz_si256(eq_tgt, eq_tgt)) return min_target;

            __m256i ge = _mm256_cmpeq_epi8(_mm256_max_epu8(chunk, tgt_vec), chunk);
            __m256i filtered = _mm256_blendv_epi8(all_ff, chunk, ge);
            min_acc = _mm256_min_epu8(min_acc, filtered);
        }

        __m128i m128 = _mm_min_epu8(_mm256_castsi256_si128(min_acc), _mm256_extracti128_si256(min_acc, 1));
        m128 = _mm_min_epu8(m128, _mm_srli_si128(m128, 8));
        m128 = _mm_min_epu8(m128, _mm_srli_si128(m128, 4));
        m128 = _mm_min_epu8(m128, _mm_srli_si128(m128, 2));
        m128 = _mm_min_epu8(m128, _mm_srli_si128(m128, 1));
        uint8_t mb = static_cast<uint8_t>(_mm_extract_epi8(m128, 0));

        if (mb < 255) return mb;
        if (std::memchr(ptr, 255, len) != nullptr) return 255;
        return 256;
    }

    size_t space_bytes() const {
        return data.size() + superblocks.size() * sizeof(Superblock) + blocks.size() * sizeof(Block);
    }
};

} // namespace cgd::ring::detail

#endif // CGD_RING_STORAGE_BYTE_LEVEL_HPP
