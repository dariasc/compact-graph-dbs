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

#if (defined(__GNUC__) || defined(__clang__)) && !defined(CGD_NO_AVX2)
#pragma GCC push_options
#pragma GCC target("avx2,bmi2")
#define CGD_ALWAYS_INLINE __attribute__((always_inline)) inline
#elif defined(__GNUC__) || defined(__clang__)
#define CGD_ALWAYS_INLINE __attribute__((always_inline)) inline
#else
#define CGD_ALWAYS_INLINE inline
#endif

namespace cgd::ring::detail {

#if defined(CGD_NO_AVX2)
static CGD_ALWAYS_INLINE uint32_t sse_popcnt32(uint32_t x) {
    return static_cast<uint32_t>(__builtin_popcount(x));
}

static CGD_ALWAYS_INLINE uint32_t sse_select_in_word32(uint32_t w, uint32_t r) {
    for (uint32_t k = 0; k < r; ++k) w &= w - 1;
    return static_cast<uint32_t>(__builtin_ctz(w));
}

static CGD_ALWAYS_INLINE uint32_t sse_count_bytes(const uint8_t* ptr, size_t len, uint8_t c) {
    const __m128i tgt = _mm_set1_epi8(static_cast<char>(c));
    const __m128i zero = _mm_setzero_si128();
    uint32_t total = 0;
    size_t i = 0;
    while (i + 16 <= len) {
        __m128i acc = zero;
        const size_t lim = std::min(len, i + 16 * 255);
        for (; i + 16 <= lim; i += 16) {
            acc = _mm_sub_epi8(acc, _mm_cmpeq_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(ptr + i)), tgt));
        }
        __m128i sums = _mm_sad_epu8(acc, zero);
        total += static_cast<uint32_t>(_mm_cvtsi128_si64(sums) + _mm_extract_epi64(sums, 1));
    }
    if (i < len) {
        const size_t rem = len - i;
        uint32_t mask = static_cast<uint32_t>(
            _mm_movemask_epi8(_mm_cmpeq_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(ptr + i)), tgt)));
        total += sse_popcnt32(mask & ((1U << rem) - 1U));
    }
    return total;
}

static CGD_ALWAYS_INLINE void sse_pack_seen_mask(const uint8_t seen[256], uint64_t present[4]) {
    const __m128i zero = _mm_setzero_si128();
    for (int w = 0; w < 4; ++w) {
        uint64_t m = 0;
        for (int j = 0; j < 4; ++j) {
            __m128i v = _mm_load_si128(reinterpret_cast<const __m128i*>(seen + w * 64 + j * 16));
            uint64_t mj = (~static_cast<uint32_t>(_mm_movemask_epi8(_mm_cmpeq_epi8(v, zero)))) & 0xFFFFU;
            m |= mj << (j * 16);
        }
        present[w] = m;
    }
}

static CGD_ALWAYS_INLINE __m128i sse_filter_ge_u8(__m128i chunk, __m128i tgt, __m128i all_ff) {
    __m128i ge = _mm_cmpeq_epi8(_mm_max_epu8(chunk, tgt), chunk);
    return _mm_blendv_epi8(all_ff, chunk, ge);
}

static CGD_ALWAYS_INLINE uint32_t sse_finish_min_ge(__m128i m128, const uint8_t* ptr, size_t len) {
    m128 = _mm_min_epu8(m128, _mm_srli_si128(m128, 8));
    m128 = _mm_min_epu8(m128, _mm_srli_si128(m128, 4));
    m128 = _mm_min_epu8(m128, _mm_srli_si128(m128, 2));
    m128 = _mm_min_epu8(m128, _mm_srli_si128(m128, 1));
    uint8_t mb = static_cast<uint8_t>(_mm_extract_epi8(m128, 0));
    if (mb < 255) return mb;
    return (std::memchr(ptr, 255, len) != nullptr) ? 255U : 256U;
}

static CGD_ALWAYS_INLINE uint32_t sse_raw_min_ge(const uint8_t* ptr, size_t len, uint8_t min_target) {
    if (len == 0) return 256;
    const __m128i tgt = _mm_set1_epi8(static_cast<char>(min_target));
    const __m128i all_ff = _mm_set1_epi8(static_cast<char>(0xFF));
    if (len < 16) {
        const __m128i indices = _mm_setr_epi8(0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15);
        __m128i chunk = _mm_loadu_si128(reinterpret_cast<const __m128i*>(ptr));
        __m128i in_range = _mm_cmpgt_epi8(_mm_set1_epi8(static_cast<char>(len)), indices);
        __m128i eq_tgt = _mm_and_si128(in_range, _mm_cmpeq_epi8(chunk, tgt));
        if (!_mm_testz_si128(eq_tgt, eq_tgt)) return min_target;
        __m128i ge = _mm_cmpeq_epi8(_mm_max_epu8(chunk, tgt), chunk);
        return sse_finish_min_ge(_mm_blendv_epi8(all_ff, chunk, _mm_and_si128(in_range, ge)), ptr, len);
    }
    __m128i acc = all_ff;
    size_t i = 0;
    for (; i + 16 <= len; i += 16) {
        __m128i c0 = _mm_loadu_si128(reinterpret_cast<const __m128i*>(ptr + i));
        __m128i eq = _mm_cmpeq_epi8(c0, tgt);
        if (!_mm_testz_si128(eq, eq)) return min_target;
        acc = _mm_min_epu8(acc, sse_filter_ge_u8(c0, tgt, all_ff));
    }
    if (i < len) {
        __m128i c0 = _mm_loadu_si128(reinterpret_cast<const __m128i*>(ptr + len - 16));
        __m128i eq = _mm_cmpeq_epi8(c0, tgt);
        if (!_mm_testz_si128(eq, eq)) return min_target;
        acc = _mm_min_epu8(acc, sse_filter_ge_u8(c0, tgt, all_ff));
    }
    return sse_finish_min_ge(acc, ptr, len);
}

static CGD_ALWAYS_INLINE uint32_t sse_diff_mask16x8(const uint16_t* b_s, const uint16_t* b_e, uint32_t c0) {
    __m128i eq = _mm_cmpeq_epi16(_mm_loadu_si128(reinterpret_cast<const __m128i*>(b_s + c0)),
                                 _mm_loadu_si128(reinterpret_cast<const __m128i*>(b_e + c0)));
    return (~static_cast<uint32_t>(_mm_movemask_epi8(_mm_packs_epi16(eq, _mm_setzero_si128())))) & 0xFFU;
}

static CGD_ALWAYS_INLINE uint32_t sse_diff_mask32x4(const uint32_t* sb_s, const uint16_t* b_s,
                                                    const uint32_t* sb_e, const uint16_t* b_e, uint32_t c0) {
    __m128i cs = _mm_add_epi32(_mm_loadu_si128(reinterpret_cast<const __m128i*>(sb_s + c0)),
                               _mm_cvtepu16_epi32(_mm_loadl_epi64(reinterpret_cast<const __m128i*>(b_s + c0))));
    __m128i ce = _mm_add_epi32(_mm_loadu_si128(reinterpret_cast<const __m128i*>(sb_e + c0)),
                               _mm_cvtepu16_epi32(_mm_loadl_epi64(reinterpret_cast<const __m128i*>(b_e + c0))));
    return (~static_cast<uint32_t>(_mm_movemask_ps(_mm_castsi128_ps(_mm_cmpeq_epi32(cs, ce))))) & 0xFU;
}
#endif

template <size_t B_SIZE = 2048, size_t S_SIZE = 65536>
class BidirectionalByteRank {
private:
#if defined(CGD_NO_AVX2)
    static CGD_ALWAYS_INLINE uint32_t count_bytes(const uint8_t* ptr, size_t len, uint8_t c) {
        return sse_count_bytes(ptr, len, c);
    }
    static CGD_ALWAYS_INLINE void pack_seen_mask(const uint8_t seen[256], uint64_t present[4]) {
        sse_pack_seen_mask(seen, present);
    }
#else
    static CGD_ALWAYS_INLINE uint32_t count_bytes(const uint8_t* ptr, size_t len, uint8_t c) {
        return count_bytes_avx2(ptr, len, _mm256_set1_epi8(static_cast<char>(c)));
    }
    static CGD_ALWAYS_INLINE uint32_t count_bytes_avx2(const uint8_t* ptr, size_t len, __m256i tgt) {
        if (len <= 32) {
            __m256i chunk = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(ptr));
            uint32_t mask = _mm256_movemask_epi8(_mm256_cmpeq_epi8(chunk, tgt));
            uint32_t valid = (len == 32) ? 0xFFFFFFFFU : ((1U << len) - 1);
            return _mm_popcnt_u32(mask & valid);
        }
        if (len <= 64) {
            __m256i c0 = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(ptr));
            __m256i c1 = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(ptr + 32));
            uint32_t m0 = _mm256_movemask_epi8(_mm256_cmpeq_epi8(c0, tgt));
            uint32_t m1 = _mm256_movemask_epi8(_mm256_cmpeq_epi8(c1, tgt));
            size_t rem = len - 32;
            uint32_t valid_m1 = (rem == 32) ? 0xFFFFFFFFU : ((1U << rem) - 1);
            return _mm_popcnt_u32(m0) + _mm_popcnt_u32(m1 & valid_m1);
        }

        __m256i accum0 = _mm256_setzero_si256();
        __m256i accum1 = _mm256_setzero_si256();
        size_t i = 0;
        for (; i + 64 <= len; i += 64) {
            __m256i c0 = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(ptr + i));
            __m256i c1 = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(ptr + i + 32));
            accum0 = _mm256_sub_epi8(accum0, _mm256_cmpeq_epi8(c0, tgt));
            accum1 = _mm256_sub_epi8(accum1, _mm256_cmpeq_epi8(c1, tgt));
        }
        if (i + 32 <= len) {
            __m256i chunk = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(ptr + i));
            accum0 = _mm256_sub_epi8(accum0, _mm256_cmpeq_epi8(chunk, tgt));
            i += 32;
        }
        __m256i sums = _mm256_sad_epu8(_mm256_add_epi8(accum0, accum1), _mm256_setzero_si256());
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

    static CGD_ALWAYS_INLINE void pack_seen_mask(const uint8_t seen[256], uint64_t present[4]) {
        const __m256i zero = _mm256_setzero_si256();
        for (int w = 0; w < 4; ++w) {
            __m256i v0 = _mm256_load_si256(reinterpret_cast<const __m256i*>(seen + w * 64));
            __m256i v1 = _mm256_load_si256(reinterpret_cast<const __m256i*>(seen + w * 64 + 32));
            uint32_t m0 = ~static_cast<uint32_t>(_mm256_movemask_epi8(_mm256_cmpeq_epi8(v0, zero)));
            uint32_t m1 = ~static_cast<uint32_t>(_mm256_movemask_epi8(_mm256_cmpeq_epi8(v1, zero)));
            present[w] = static_cast<uint64_t>(m0) | (static_cast<uint64_t>(m1) << 32);
        }
    }

    static CGD_ALWAYS_INLINE __m256i filter_ge_u8(__m256i chunk, __m256i tgt, __m256i all_ff) {
        __m256i ge = _mm256_cmpeq_epi8(_mm256_max_epu8(chunk, tgt), chunk);
        return _mm256_blendv_epi8(all_ff, chunk, ge);
    }

    static CGD_ALWAYS_INLINE uint32_t finish_min_ge(__m256i min_acc, const uint8_t* ptr, size_t len) {
        __m128i m128 = _mm_min_epu8(_mm256_castsi256_si128(min_acc), _mm256_extracti128_si256(min_acc, 1));
        m128 = _mm_min_epu8(m128, _mm_srli_si128(m128, 8));
        m128 = _mm_min_epu8(m128, _mm_srli_si128(m128, 4));
        m128 = _mm_min_epu8(m128, _mm_srli_si128(m128, 2));
        m128 = _mm_min_epu8(m128, _mm_srli_si128(m128, 1));
        uint8_t mb = static_cast<uint8_t>(_mm_extract_epi8(m128, 0));
        if (mb < 255) return mb;
        return (std::memchr(ptr, 255, len) != nullptr) ? 255U : 256U;
    }
#endif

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

        if (offset > B_SIZE / 2 && (b_idx + 1) * B_SIZE <= n) {
            const uint8_t* ptr = data.data() + idx;
            __builtin_prefetch(ptr, 0, 0);
            __builtin_prefetch(ptr + 64, 0, 0);
            size_t next_b = b_idx + 1;
            size_t next_pos = next_b * B_SIZE;
            uint32_t total = superblocks[next_pos / S_SIZE].count[c] + blocks[next_b].count[c];
            return total - count_bytes(ptr, next_pos - idx, c);
        }

        const uint8_t* ptr = data.data() + block_start;
        __builtin_prefetch(ptr, 0, 0);
        __builtin_prefetch(ptr + 64, 0, 0);
        uint32_t total = superblocks[idx / S_SIZE].count[c] + blocks[b_idx].count[c];
        return total + count_bytes(ptr, offset, c);
    }

    inline uint32_t rank_prefetch_next(
        uint8_t c, size_t idx,
        const BidirectionalByteRank* next_idx, uint8_t next_c, uint64_t cur_C) const {
        if (__builtin_expect(idx == 0, 0)) return 0;
        if (__builtin_expect(idx > n, 0)) idx = n;

        const size_t b_idx = idx / B_SIZE;
        const size_t block_start = b_idx * B_SIZE;
        const size_t offset = idx - block_start;

        auto prefetch_next = [&](uint32_t total) {
            if (next_idx) {
                const uint64_t est = cur_C + total;
                if (est <= next_idx->n) {
                    const size_t nb = est / B_SIZE;
                    const size_t nsb = est / S_SIZE;
                    __builtin_prefetch(&next_idx->superblocks[nsb].count[next_c], 0, 1);
                    __builtin_prefetch(&next_idx->blocks[nb].count[next_c], 0, 1);
                    const size_t noff = est - nb * B_SIZE;
                    const uint8_t* dp = (noff > B_SIZE / 2)
                        ? (next_idx->data.data() + est)
                        : (next_idx->data.data() + nb * B_SIZE);
                    __builtin_prefetch(dp, 0, 0);
                    __builtin_prefetch(dp + 64, 0, 0);
                }
            }
        };

        if (offset > B_SIZE / 2 && (b_idx + 1) * B_SIZE <= n) {
            const uint8_t* ptr = data.data() + idx;
            const size_t next_b = b_idx + 1;
            const size_t next_pos = next_b * B_SIZE;
            const uint32_t total = superblocks[next_pos / S_SIZE].count[c] + blocks[next_b].count[c];
            prefetch_next(total);
            return total - count_bytes(ptr, next_pos - idx, c);
        }

        const uint8_t* ptr = data.data() + block_start;
        const uint32_t total = superblocks[idx / S_SIZE].count[c] + blocks[b_idx].count[c];
        prefetch_next(total);
        return total + count_bytes(ptr, offset, c);
    }

    inline uint32_t rank_prefetch_data(
        uint8_t c, size_t idx, const BidirectionalByteRank* next_idx, uint64_t cur_C) const {
        if (__builtin_expect(idx == 0, 0)) return 0;
        if (__builtin_expect(idx > n, 0)) idx = n;

        const size_t b_idx = idx / B_SIZE;
        const size_t block_start = b_idx * B_SIZE;
        const size_t offset = idx - block_start;

        auto prefetch_data = [&](uint32_t total) {
            if (next_idx) {
                const uint64_t est = cur_C + total;
                if (est <= next_idx->n) {
                    __builtin_prefetch(next_idx->data.data() + est, 0, 0);
                    __builtin_prefetch(next_idx->data.data() + est + 64, 0, 0);
                }
            }
        };

        if (offset > B_SIZE / 2 && (b_idx + 1) * B_SIZE <= n) {
            const uint8_t* ptr = data.data() + idx;
            const size_t next_b = b_idx + 1;
            const size_t next_pos = next_b * B_SIZE;
            const uint32_t total = superblocks[next_pos / S_SIZE].count[c] + blocks[next_b].count[c];
            prefetch_data(total);
            return total - count_bytes(ptr, next_pos - idx, c);
        }

        const uint8_t* ptr = data.data() + block_start;
        const uint32_t total = superblocks[idx / S_SIZE].count[c] + blocks[b_idx].count[c];
        prefetch_data(total);
        return total + count_bytes(ptr, offset, c);
    }

    inline size_t select(uint8_t c, size_t k) const {
        if (__builtin_expect(n == 0, 0)) return 0;
        size_t num_sb = (n + S_SIZE - 1) / S_SIZE;
        if (__builtin_expect(k >= superblocks[num_sb].count[c], 0)) return n;

        size_t low_sb = 0, high_sb = num_sb - 1, sb = 0;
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

        size_t low_b = start_b, high_b = end_b - 1, b = start_b;
        while (low_b <= high_b) {
            size_t mid = low_b + (high_b - low_b) / 2;
            if (superblocks[sb].count[c] + blocks[mid].count[c] <= k) {
                b = mid;
                low_b = mid + 1;
            } else {
                if (mid == 0) break;
                high_b = mid - 1;
            }
        }

        uint32_t rem = k - (superblocks[sb].count[c] + blocks[b].count[c]);
        size_t pos = b * B_SIZE;
        size_t limit = std::min(pos + B_SIZE, n);

#if defined(CGD_NO_AVX2)
        const __m128i tgt = _mm_set1_epi8(static_cast<char>(c));
        while (pos + 16 <= limit) {
            uint32_t mask = static_cast<uint32_t>(_mm_movemask_epi8(
                _mm_cmpeq_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(&data[pos])), tgt)));
            uint32_t pop = sse_popcnt32(mask);
            if (rem < pop) return pos + sse_select_in_word32(mask, rem);
            rem -= pop;
            pos += 16;
        }
#else
        __m256i tgt = _mm256_set1_epi8(static_cast<char>(c));
        while (pos + 32 <= limit) {
            __m256i chunk = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(&data[pos]));
            uint32_t mask = _mm256_movemask_epi8(_mm256_cmpeq_epi8(chunk, tgt));
            uint32_t pop = _mm_popcnt_u32(mask);
            if (rem < pop) {
                return pos + __builtin_ctz(_pdep_u32(1U << rem, mask));
            }
            rem -= pop;
            pos += 32;
        }
#endif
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
        return superblocks[(b_idx * B_SIZE) / S_SIZE].count[c] + blocks[b_idx].count[c];
    }

    inline void collect_present_bytes(size_t l, size_t r, uint64_t present[4]) const {
        present[0] = present[1] = present[2] = present[3] = 0;
        if (__builtin_expect(l > r, 0)) return;
        const size_t len = r - l + 1;
        const uint8_t* ptr = data.data();
        alignas(32) uint8_t seen[256] = {};

        if (len < 2 * B_SIZE) {
            size_t i = l;
            for (; i + 4 <= r + 1; i += 4) {
                seen[ptr[i]] = 1;
                seen[ptr[i + 1]] = 1;
                seen[ptr[i + 2]] = 1;
                seen[ptr[i + 3]] = 1;
            }
            for (; i <= r; ++i) seen[ptr[i]] = 1;
            pack_seen_mask(seen, present);
            return;
        }

        const size_t b_start = (l + B_SIZE - 1) / B_SIZE;
        const size_t b_end = (r + 1) / B_SIZE;
        for (size_t i = l; i < b_start * B_SIZE; ++i) seen[ptr[i]] = 1;
        for (size_t i = b_end * B_SIZE; i <= r; ++i) seen[ptr[i]] = 1;
        pack_seen_mask(seen, present);

        if (b_end > b_start) {
            const size_t sb_start = (b_start * B_SIZE) / S_SIZE;
            const size_t sb_end = (b_end * B_SIZE) / S_SIZE;
            const uint16_t* b_s = blocks[b_start].count;
            const uint16_t* b_e = blocks[b_end].count;
#if defined(CGD_NO_AVX2)
            if (sb_start == sb_end) {
                for (int w = 0; w < 4; ++w) {
                    uint64_t word_mask = 0;
                    for (int j = 0; j < 8; ++j)
                        word_mask |= static_cast<uint64_t>(sse_diff_mask16x8(b_s, b_e, w * 64 + j * 8)) << (j * 8);
                    present[w] |= word_mask;
                }
            } else {
                const uint32_t* sb_s = superblocks[sb_start].count;
                const uint32_t* sb_e = superblocks[sb_end].count;
                for (int w = 0; w < 4; ++w) {
                    uint64_t word_mask = 0;
                    for (int j = 0; j < 16; ++j)
                        word_mask |= static_cast<uint64_t>(sse_diff_mask32x4(sb_s, b_s, sb_e, b_e, w * 64 + j * 4)) << (j * 4);
                    present[w] |= word_mask;
                }
            }
#else
            if (sb_start == sb_end) {
                for (int w = 0; w < 4; ++w) {
                    uint64_t word_mask = 0;
                    for (int j = 0; j < 4; ++j) {
                        int c = w * 64 + j * 16;
                        __m256i vs = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(b_s + c));
                        __m256i ve = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(b_e + c));
                        uint32_t m32 = ~static_cast<uint32_t>(_mm256_movemask_epi8(_mm256_cmpeq_epi16(vs, ve)));
                        word_mask |= static_cast<uint64_t>(_pext_u32(m32, 0x55555555U)) << (j * 16);
                    }
                    present[w] |= word_mask;
                }
            } else {
                const uint32_t* sb_s = superblocks[sb_start].count;
                const uint32_t* sb_e = superblocks[sb_end].count;
                for (int w = 0; w < 4; ++w) {
                    uint64_t word_mask = 0;
                    for (int j = 0; j < 8; ++j) {
                        int c = w * 64 + j * 8;
                        __m256i cs = _mm256_add_epi32(
                            _mm256_loadu_si256(reinterpret_cast<const __m256i*>(sb_s + c)),
                            _mm256_cvtepu16_epi32(_mm_loadu_si128(reinterpret_cast<const __m128i*>(b_s + c))));
                        __m256i ce = _mm256_add_epi32(
                            _mm256_loadu_si256(reinterpret_cast<const __m256i*>(sb_e + c)),
                            _mm256_cvtepu16_epi32(_mm_loadu_si128(reinterpret_cast<const __m128i*>(b_e + c))));
                        __m256i eq = _mm256_cmpeq_epi32(cs, ce);
                        uint32_t m8 = (~static_cast<uint32_t>(_mm256_movemask_ps(_mm256_castsi256_ps(eq)))) & 0xFFU;
                        word_mask |= static_cast<uint64_t>(m8) << (j * 8);
                    }
                    present[w] |= word_mask;
                }
            }
#endif
        }
    }

    inline uint32_t find_first_block_cand(size_t b_start, size_t b_end,
                                          uint32_t cand_start, uint32_t cand_limit) const {
        const size_t sb_s_idx = (b_start * B_SIZE) / S_SIZE;
        const size_t sb_e_idx = (b_end * B_SIZE) / S_SIZE;
        const uint16_t* b_s = blocks[b_start].count;
        const uint16_t* b_e = blocks[b_end].count;

        uint32_t cand = cand_start;
#if defined(CGD_NO_AVX2)
        if (sb_s_idx == sb_e_idx) {
            for (; cand + 8 <= cand_limit; cand += 8) {
                uint32_t m8 = sse_diff_mask16x8(b_s, b_e, cand);
                if (m8 != 0) return cand + static_cast<uint32_t>(__builtin_ctz(m8));
            }
            for (; cand < cand_limit; ++cand) {
                if (b_e[cand] > b_s[cand]) return cand;
            }
            return cand_limit;
        }
        {
            const uint32_t* sb_s = superblocks[sb_s_idx].count;
            const uint32_t* sb_e = superblocks[sb_e_idx].count;
            for (; cand + 4 <= cand_limit; cand += 4) {
                uint32_t m4 = sse_diff_mask32x4(sb_s, b_s, sb_e, b_e, cand);
                if (m4 != 0) return cand + static_cast<uint32_t>(__builtin_ctz(m4));
            }
            for (; cand < cand_limit; ++cand) {
                if (sb_e[cand] + b_e[cand] > sb_s[cand] + b_s[cand]) return cand;
            }
            return cand_limit;
        }
#else
        if (sb_s_idx == sb_e_idx) {
            for (; cand + 16 <= cand_limit; cand += 16) {
                __m256i vs = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(b_s + cand));
                __m256i ve = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(b_e + cand));
                uint32_t m32 = ~static_cast<uint32_t>(_mm256_movemask_epi8(_mm256_cmpeq_epi16(vs, ve)));
                uint32_t m16 = _pext_u32(m32, 0x55555555U);
                if (m16 != 0) return cand + static_cast<uint32_t>(__builtin_ctz(m16));
            }
            for (; cand < cand_limit; ++cand) {
                if (b_e[cand] > b_s[cand]) return cand;
            }
            return cand_limit;
        }

        const uint32_t* sb_s = superblocks[sb_s_idx].count;
        const uint32_t* sb_e = superblocks[sb_e_idx].count;
        for (; cand + 8 <= cand_limit; cand += 8) {
            __m256i cs = _mm256_add_epi32(
                _mm256_loadu_si256(reinterpret_cast<const __m256i*>(sb_s + cand)),
                _mm256_cvtepu16_epi32(_mm_loadu_si128(reinterpret_cast<const __m128i*>(b_s + cand))));
            __m256i ce = _mm256_add_epi32(
                _mm256_loadu_si256(reinterpret_cast<const __m256i*>(sb_e + cand)),
                _mm256_cvtepu16_epi32(_mm_loadu_si128(reinterpret_cast<const __m128i*>(b_e + cand))));
            __m256i eq = _mm256_cmpeq_epi32(cs, ce);
            uint32_t m8 = (~static_cast<uint32_t>(_mm256_movemask_ps(_mm256_castsi256_ps(eq)))) & 0xFFU;
            if (m8 != 0) return cand + static_cast<uint32_t>(__builtin_ctz(m8));
        }
        for (; cand < cand_limit; ++cand) {
            if (sb_e[cand] + b_e[cand] > sb_s[cand] + b_s[cand]) return cand;
        }
        return cand_limit;
#endif
    }

    inline uint32_t count_in_slice(size_t l, size_t r, uint8_t c) const {
        if (__builtin_expect(l > r, 0)) return 0;
        return count_bytes(data.data() + l, r - l + 1, c);
    }

    inline std::pair<size_t, size_t> rank_pair(uint8_t c, size_t l, size_t r_plus_1) const {
        size_t rl = rank(c, l);
        if (__builtin_expect(l >= r_plus_1, 0)) return {rl, rl};
        if (l / B_SIZE == (r_plus_1 - 1) / B_SIZE || (r_plus_1 - l) <= 128) {
            return {rl, rl + count_in_slice(l, r_plus_1 - 1, c)};
        }
        return {rl, rank(c, r_plus_1)};
    }

    inline std::pair<size_t, size_t> rank_pair_prefetch_next(
        uint8_t c, size_t l, size_t r_plus_1,
        const BidirectionalByteRank* next_idx, uint8_t next_c, uint64_t cur_C) const {
        size_t rl = rank_prefetch_next(c, l, next_idx, next_c, cur_C);
        if (__builtin_expect(l >= r_plus_1, 0)) return {rl, rl};
        if (l / B_SIZE == (r_plus_1 - 1) / B_SIZE || (r_plus_1 - l) <= 128) {
            return {rl, rl + count_in_slice(l, r_plus_1 - 1, c)};
        }
        return {rl, rank_prefetch_next(c, r_plus_1, next_idx, next_c, cur_C)};
    }

    inline std::pair<size_t, size_t> rank_pair_prefetch_data(
        uint8_t c, size_t l, size_t r_plus_1,
        const BidirectionalByteRank* next_idx, uint64_t cur_C) const {
        size_t rl = rank_prefetch_data(c, l, next_idx, cur_C);
        if (__builtin_expect(l >= r_plus_1, 0)) return {rl, rl};
        if (l / B_SIZE == (r_plus_1 - 1) / B_SIZE || (r_plus_1 - l) <= 128) {
            return {rl, rl + count_in_slice(l, r_plus_1 - 1, c)};
        }
        return {rl, rank(c, r_plus_1)};
    }

    inline void rank_all_at(size_t idx, uint32_t out_ranks[256]) const {
        if (__builtin_expect(idx == 0, 0)) {
            std::memset(out_ranks, 0, 256 * sizeof(uint32_t));
            return;
        }
        if (__builtin_expect(idx > n, 0)) idx = n;

        const size_t b_idx = idx / B_SIZE;
        const size_t block_start = b_idx * B_SIZE;
        const size_t offset = idx - block_start;
        const uint8_t* ptr = data.data();

        auto add_hist_4x = [&](size_t s, size_t e, bool subtract,
                               const uint32_t* sb_cnt, const uint16_t* b_cnt) {
            alignas(32) uint16_t h[4][256] = {};
            size_t i = s;
            for (; i + 4 <= e; i += 4) {
                h[0][ptr[i]]++;
                h[1][ptr[i + 1]]++;
                h[2][ptr[i + 2]]++;
                h[3][ptr[i + 3]]++;
            }
            for (; i < e; ++i) h[0][ptr[i]]++;
#if defined(CGD_NO_AVX2)
            for (int c = 0; c < 256; ++c) {
                uint32_t base = sb_cnt[c] + b_cnt[c];
                uint32_t tail = static_cast<uint16_t>(h[0][c] + h[1][c] + h[2][c] + h[3][c]);
                out_ranks[c] = subtract ? base - tail : base + tail;
            }
#else
            for (int c = 0; c < 256; c += 8) {
                __m256i base = _mm256_add_epi32(
                    _mm256_loadu_si256(reinterpret_cast<const __m256i*>(sb_cnt + c)),
                    _mm256_cvtepu16_epi32(_mm_loadu_si128(reinterpret_cast<const __m128i*>(b_cnt + c))));
                __m128i s01 = _mm_add_epi16(_mm_load_si128(reinterpret_cast<const __m128i*>(h[0] + c)),
                                            _mm_load_si128(reinterpret_cast<const __m128i*>(h[1] + c)));
                __m128i s23 = _mm_add_epi16(_mm_load_si128(reinterpret_cast<const __m128i*>(h[2] + c)),
                                            _mm_load_si128(reinterpret_cast<const __m128i*>(h[3] + c)));
                __m256i tail32 = _mm256_cvtepu16_epi32(_mm_add_epi16(s01, s23));
                __m256i res = subtract ? _mm256_sub_epi32(base, tail32) : _mm256_add_epi32(base, tail32);
                _mm256_storeu_si256(reinterpret_cast<__m256i*>(out_ranks + c), res);
            }
#endif
        };

        if (offset > B_SIZE / 2 && (b_idx + 1) * B_SIZE <= n) {
            const size_t next_b = b_idx + 1;
            const size_t next_pos = next_b * B_SIZE;
            add_hist_4x(idx, next_pos, true, superblocks[next_pos / S_SIZE].count, blocks[next_b].count);
            return;
        }
        add_hist_4x(block_start, idx, false, superblocks[idx / S_SIZE].count, blocks[b_idx].count);
    }

    inline uint32_t simd_scan_min_ge(size_t l, size_t r, uint8_t min_target) const {
        if (__builtin_expect(l > r, 0)) return 256;
        const size_t len = r - l + 1;
        const uint8_t* ptr = data.data() + l;
#if defined(CGD_NO_AVX2)
        return sse_raw_min_ge(ptr, len, min_target);
#else
        const __m256i tgt = _mm256_set1_epi8(static_cast<char>(min_target));
        const __m256i all_ff = _mm256_set1_epi8(static_cast<char>(0xFF));

        if (len < 32) {
            const __m256i indices = _mm256_setr_epi8(
                0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15,
                16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31);
            __m256i chunk = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(ptr));
            __m256i in_range = _mm256_cmpgt_epi8(_mm256_set1_epi8(static_cast<char>(len)), indices);
            __m256i eq_tgt = _mm256_and_si256(in_range, _mm256_cmpeq_epi8(chunk, tgt));
            if (!_mm256_testz_si256(eq_tgt, eq_tgt)) return min_target;
            __m256i ge = _mm256_cmpeq_epi8(_mm256_max_epu8(chunk, tgt), chunk);
            return finish_min_ge(_mm256_blendv_epi8(all_ff, chunk, _mm256_and_si256(in_range, ge)), ptr, len);
        }

        if (len <= 512) {
            __m256i acc0 = all_ff, acc1 = all_ff, acc2 = all_ff, acc3 = all_ff;
            size_t i = 0;
            for (; i + 128 <= len; i += 128) {
                acc0 = _mm256_min_epu8(acc0, filter_ge_u8(_mm256_loadu_si256(reinterpret_cast<const __m256i*>(ptr + i)), tgt, all_ff));
                acc1 = _mm256_min_epu8(acc1, filter_ge_u8(_mm256_loadu_si256(reinterpret_cast<const __m256i*>(ptr + i + 32)), tgt, all_ff));
                acc2 = _mm256_min_epu8(acc2, filter_ge_u8(_mm256_loadu_si256(reinterpret_cast<const __m256i*>(ptr + i + 64)), tgt, all_ff));
                acc3 = _mm256_min_epu8(acc3, filter_ge_u8(_mm256_loadu_si256(reinterpret_cast<const __m256i*>(ptr + i + 96)), tgt, all_ff));
            }
            for (; i + 32 <= len; i += 32) {
                acc0 = _mm256_min_epu8(acc0, filter_ge_u8(_mm256_loadu_si256(reinterpret_cast<const __m256i*>(ptr + i)), tgt, all_ff));
            }
            __m256i min_acc = _mm256_min_epu8(_mm256_min_epu8(acc0, acc1), _mm256_min_epu8(acc2, acc3));
            if (i < len) {
                min_acc = _mm256_min_epu8(min_acc, filter_ge_u8(_mm256_loadu_si256(reinterpret_cast<const __m256i*>(ptr + len - 32)), tgt, all_ff));
            }
            return finish_min_ge(min_acc, ptr, len);
        }

        // Wide intervals (len > 512): early testz exit every 64 bytes
        __m256i acc0 = all_ff, acc1 = all_ff;
        size_t i = 0;
        for (; i + 64 <= len; i += 64) {
            __m256i c0 = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(ptr + i));
            __m256i c1 = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(ptr + i + 32));
            __m256i eq_tgt = _mm256_or_si256(_mm256_cmpeq_epi8(c0, tgt), _mm256_cmpeq_epi8(c1, tgt));
            if (!_mm256_testz_si256(eq_tgt, eq_tgt)) return min_target;
            acc0 = _mm256_min_epu8(acc0, filter_ge_u8(c0, tgt, all_ff));
            acc1 = _mm256_min_epu8(acc1, filter_ge_u8(c1, tgt, all_ff));
        }
        if (i + 32 <= len) {
            __m256i c0 = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(ptr + i));
            __m256i eq_tgt = _mm256_cmpeq_epi8(c0, tgt);
            if (!_mm256_testz_si256(eq_tgt, eq_tgt)) return min_target;
            acc0 = _mm256_min_epu8(acc0, filter_ge_u8(c0, tgt, all_ff));
            i += 32;
        }
        __m256i min_acc = _mm256_min_epu8(acc0, acc1);
        if (i < len) {
            __m256i c = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(ptr + len - 32));
            __m256i eq_tgt = _mm256_cmpeq_epi8(c, tgt);
            if (!_mm256_testz_si256(eq_tgt, eq_tgt)) return min_target;
            min_acc = _mm256_min_epu8(min_acc, filter_ge_u8(c, tgt, all_ff));
        }
        return finish_min_ge(min_acc, ptr, len);
#endif
    }

    size_t space_bytes() const {
        return data.size() + superblocks.size() * sizeof(Superblock) + blocks.size() * sizeof(Block);
    }
};

} // namespace cgd::ring::detail

#undef CGD_ALWAYS_INLINE
#if (defined(__GNUC__) || defined(__clang__)) && !defined(CGD_NO_AVX2)
#pragma GCC pop_options
#endif

#endif // CGD_RING_STORAGE_BYTE_LEVEL_HPP
