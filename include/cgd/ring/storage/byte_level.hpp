/*
 * byte_level.hpp
 *
 * Bidirectional Byte Rank Index with 2-level sampling (Superblock/Block)
 * and AVX2 SIMD scanning.
 */

#ifndef CGD_RING_STORAGE_BYTE_LEVEL_HPP
#define CGD_RING_STORAGE_BYTE_LEVEL_HPP

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <immintrin.h>
#include <iostream>
#include <utility>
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

static CGD_ALWAYS_INLINE size_t sse_select_in_word64(uint64_t w, uint32_t r) {
    for (uint32_t k = 0; k < r; ++k) w &= w - 1;
    return static_cast<size_t>(__builtin_ctzll(w));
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

static CGD_ALWAYS_INLINE void sse_pack_seen_mask_or(const uint8_t seen[256], uint64_t present[4]) {
    const __m128i zero = _mm_setzero_si128();
    for (int w = 0; w < 4; ++w) {
        uint64_t m = 0;
        for (int j = 0; j < 4; ++j) {
            __m128i v = _mm_load_si128(reinterpret_cast<const __m128i*>(seen + w * 64 + j * 16));
            uint64_t mj = (~static_cast<uint32_t>(_mm_movemask_epi8(_mm_cmpeq_epi8(v, zero)))) & 0xFFFFU;
            m |= mj << (j * 16);
        }
        present[w] |= m;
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

static CGD_ALWAYS_INLINE size_t sse_select_bytes(const uint8_t* ptr, size_t len, uint8_t c, uint32_t rem) {
    const __m128i tgt = _mm_set1_epi8(static_cast<char>(c));
    size_t pos = 0;
    while (pos + 16 <= len) {
        uint32_t mask = static_cast<uint32_t>(
            _mm_movemask_epi8(_mm_cmpeq_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(ptr + pos)), tgt)));
        uint32_t pop = sse_popcnt32(mask);
        if (rem < pop) return pos + sse_select_in_word32(mask, rem);
        rem -= pop;
        pos += 16;
    }
    while (pos < len) {
        if (ptr[pos] == c) {
            if (rem == 0) return pos;
            rem--;
        }
        pos++;
    }
    return len;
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

static CGD_ALWAYS_INLINE bool simd_exists_byte_slice(const uint8_t* ptr, size_t len, uint8_t target) {
    if (len == 0) return false;
    const __m128i tgt = _mm_set1_epi8(static_cast<char>(target));
    size_t i = 0;
    for (; i + 16 <= len; i += 16) {
        __m128i eq = _mm_cmpeq_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(ptr + i)), tgt);
        if (!_mm_testz_si128(eq, eq)) return true;
    }
    if (i < len) {
        uint32_t mask = static_cast<uint32_t>(
            _mm_movemask_epi8(_mm_cmpeq_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(ptr + i)), tgt)));
        if (mask & ((1U << (len - i)) - 1U)) return true;
    }
    return false;
}

static CGD_ALWAYS_INLINE uint32_t simd_exists_multi_slice(const uint8_t* ptr, size_t len,
                                                          const uint8_t* syms, int cnt, uint32_t found_mask) {
    const uint32_t all_found = (1U << cnt) - 1U;
    if (len == 0 || found_mask == all_found) return found_mask;
    if (cnt == 1) return simd_exists_byte_slice(ptr, len, syms[0]) ? 1U : 0U;
    for (int t = 0; t < cnt; ++t) {
        if (!(found_mask & (1U << t)) && simd_exists_byte_slice(ptr, len, syms[t])) {
            found_mask |= (1U << t);
        }
    }
    return found_mask;
}

static CGD_ALWAYS_INLINE void simd_count_bytes_multi4(const uint8_t* ptr, size_t len,
                                                      const uint8_t syms[4], uint32_t out[4]) {
    for (int t = 0; t < 4; ++t) out[t] = sse_count_bytes(ptr, len, syms[t]);
}

static CGD_ALWAYS_INLINE void simd_count_bytes_multi2(const uint8_t* ptr, size_t len,
                                                      uint8_t s0, uint8_t s1, uint32_t& o0, uint32_t& o1) {
    o0 = sse_count_bytes(ptr, len, s0);
    o1 = sse_count_bytes(ptr, len, s1);
}

static CGD_ALWAYS_INLINE bool simd_intersect_mask256(uint64_t common[4], const uint64_t other[4]) {
    common[0] &= other[0];
    common[1] &= other[1];
    common[2] &= other[2];
    common[3] &= other[3];
    return (common[0] | common[1] | common[2] | common[3]) != 0;
}
#else
static CGD_ALWAYS_INLINE uint32_t avx2_hsum_epi8(__m256i acc) {
    __m256i sums = _mm256_sad_epu8(acc, _mm256_setzero_si256());
    return static_cast<uint32_t>(_mm256_extract_epi64(sums, 0) + _mm256_extract_epi64(sums, 1) +
                                 _mm256_extract_epi64(sums, 2) + _mm256_extract_epi64(sums, 3));
}

static CGD_ALWAYS_INLINE bool simd_exists_byte_slice(const uint8_t* ptr, size_t len, uint8_t target) {
    if (len == 0) return false;
    const __m256i tgt = _mm256_set1_epi8(static_cast<char>(target));
    size_t i = 0;
    for (; i + 64 <= len; i += 64) {
        __m256i c0 = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(ptr + i));
        __m256i c1 = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(ptr + i + 32));
        __m256i eq = _mm256_or_si256(_mm256_cmpeq_epi8(c0, tgt), _mm256_cmpeq_epi8(c1, tgt));
        if (!_mm256_testz_si256(eq, eq)) return true;
    }
    if (i + 32 <= len) {
        __m256i eq = _mm256_cmpeq_epi8(_mm256_loadu_si256(reinterpret_cast<const __m256i*>(ptr + i)), tgt);
        if (!_mm256_testz_si256(eq, eq)) return true;
        i += 32;
    }
    if (i < len) {
        size_t rem = len - i;
        uint32_t mask = static_cast<uint32_t>(
            _mm256_movemask_epi8(_mm256_cmpeq_epi8(_mm256_loadu_si256(reinterpret_cast<const __m256i*>(ptr + i)), tgt)));
        if (mask & ((1U << rem) - 1U)) return true;
    }
    return false;
}

static CGD_ALWAYS_INLINE uint32_t simd_exists_multi_slice(const uint8_t* ptr, size_t len,
                                                          const uint8_t* syms, int cnt, uint32_t found_mask) {
    const uint32_t all_found = (1U << cnt) - 1U;
    if (len == 0 || found_mask == all_found) return found_mask;
    if (cnt == 1) return simd_exists_byte_slice(ptr, len, syms[0]) ? 1U : 0U;

    const __m256i t0 = _mm256_set1_epi8(static_cast<char>(syms[0]));
    const __m256i t1 = _mm256_set1_epi8(static_cast<char>(syms[1]));
    const __m256i t2 = _mm256_set1_epi8(static_cast<char>(cnt > 2 ? syms[2] : syms[0]));
    const __m256i t3 = _mm256_set1_epi8(static_cast<char>(cnt > 3 ? syms[3] : syms[0]));

    __m256i acc0 = _mm256_setzero_si256();
    __m256i acc1 = _mm256_setzero_si256();
    __m256i acc2 = _mm256_setzero_si256();
    __m256i acc3 = _mm256_setzero_si256();

    size_t i = 0;
    while (i + 32 <= len) {
        const size_t chunk_end = std::min(len & ~size_t(31), i + 256);
        for (; i < chunk_end; i += 32) {
            __m256i v = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(ptr + i));
            acc0 = _mm256_or_si256(acc0, _mm256_cmpeq_epi8(v, t0));
            acc1 = _mm256_or_si256(acc1, _mm256_cmpeq_epi8(v, t1));
            if (cnt > 2) acc2 = _mm256_or_si256(acc2, _mm256_cmpeq_epi8(v, t2));
            if (cnt > 3) acc3 = _mm256_or_si256(acc3, _mm256_cmpeq_epi8(v, t3));
        }
        if (!_mm256_testz_si256(acc0, acc0)) found_mask |= 1U;
        if (!_mm256_testz_si256(acc1, acc1)) found_mask |= 2U;
        if (cnt > 2 && !_mm256_testz_si256(acc2, acc2)) found_mask |= 4U;
        if (cnt > 3 && !_mm256_testz_si256(acc3, acc3)) found_mask |= 8U;
        if (found_mask == all_found) return found_mask;
    }
    if (i < len) {
        const uint32_t valid = (1U << (len - i)) - 1U;
        __m256i v = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(ptr + i));
        if (!(found_mask & 1U) && (static_cast<uint32_t>(_mm256_movemask_epi8(_mm256_cmpeq_epi8(v, t0))) & valid)) found_mask |= 1U;
        if (!(found_mask & 2U) && (static_cast<uint32_t>(_mm256_movemask_epi8(_mm256_cmpeq_epi8(v, t1))) & valid)) found_mask |= 2U;
        if (cnt > 2 && !(found_mask & 4U) && (static_cast<uint32_t>(_mm256_movemask_epi8(_mm256_cmpeq_epi8(v, t2))) & valid)) found_mask |= 4U;
        if (cnt > 3 && !(found_mask & 8U) && (static_cast<uint32_t>(_mm256_movemask_epi8(_mm256_cmpeq_epi8(v, t3))) & valid)) found_mask |= 8U;
    }
    return found_mask;
}

static CGD_ALWAYS_INLINE void simd_count_bytes_multi4(const uint8_t* ptr, size_t len,
                                                      const uint8_t syms[4], uint32_t out[4]) {
    if (len == 0) {
        out[0] = out[1] = out[2] = out[3] = 0;
        return;
    }
    const __m256i t0 = _mm256_set1_epi8(static_cast<char>(syms[0]));
    const __m256i t1 = _mm256_set1_epi8(static_cast<char>(syms[1]));
    const __m256i t2 = _mm256_set1_epi8(static_cast<char>(syms[2]));
    const __m256i t3 = _mm256_set1_epi8(static_cast<char>(syms[3]));

    if (len <= 32) {
        __m256i v = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(ptr));
        uint32_t valid = (len == 32) ? 0xFFFFFFFFU : ((1U << len) - 1U);
        out[0] = _mm_popcnt_u32(static_cast<uint32_t>(_mm256_movemask_epi8(_mm256_cmpeq_epi8(v, t0))) & valid);
        out[1] = _mm_popcnt_u32(static_cast<uint32_t>(_mm256_movemask_epi8(_mm256_cmpeq_epi8(v, t1))) & valid);
        out[2] = _mm_popcnt_u32(static_cast<uint32_t>(_mm256_movemask_epi8(_mm256_cmpeq_epi8(v, t2))) & valid);
        out[3] = _mm_popcnt_u32(static_cast<uint32_t>(_mm256_movemask_epi8(_mm256_cmpeq_epi8(v, t3))) & valid);
        return;
    }

    __m256i a0 = _mm256_setzero_si256();
    __m256i a1 = _mm256_setzero_si256();
    __m256i a2 = _mm256_setzero_si256();
    __m256i a3 = _mm256_setzero_si256();

    size_t i = 0;
    for (; i + 32 <= len; i += 32) {
        __m256i v = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(ptr + i));
        a0 = _mm256_sub_epi8(a0, _mm256_cmpeq_epi8(v, t0));
        a1 = _mm256_sub_epi8(a1, _mm256_cmpeq_epi8(v, t1));
        a2 = _mm256_sub_epi8(a2, _mm256_cmpeq_epi8(v, t2));
        a3 = _mm256_sub_epi8(a3, _mm256_cmpeq_epi8(v, t3));
    }

    out[0] = avx2_hsum_epi8(a0);
    out[1] = avx2_hsum_epi8(a1);
    out[2] = avx2_hsum_epi8(a2);
    out[3] = avx2_hsum_epi8(a3);

    if (i < len) {
        uint32_t valid = (1U << (len - i)) - 1U;
        __m256i v = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(ptr + i));
        out[0] += _mm_popcnt_u32(static_cast<uint32_t>(_mm256_movemask_epi8(_mm256_cmpeq_epi8(v, t0))) & valid);
        out[1] += _mm_popcnt_u32(static_cast<uint32_t>(_mm256_movemask_epi8(_mm256_cmpeq_epi8(v, t1))) & valid);
        out[2] += _mm_popcnt_u32(static_cast<uint32_t>(_mm256_movemask_epi8(_mm256_cmpeq_epi8(v, t2))) & valid);
        out[3] += _mm_popcnt_u32(static_cast<uint32_t>(_mm256_movemask_epi8(_mm256_cmpeq_epi8(v, t3))) & valid);
    }
}

static CGD_ALWAYS_INLINE void simd_count_bytes_multi2(const uint8_t* ptr, size_t len,
                                                      uint8_t s0, uint8_t s1, uint32_t& o0, uint32_t& o1) {
    if (len == 0) {
        o0 = o1 = 0;
        return;
    }
    const __m256i t0 = _mm256_set1_epi8(static_cast<char>(s0));
    const __m256i t1 = _mm256_set1_epi8(static_cast<char>(s1));

    if (len <= 32) {
        __m256i v = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(ptr));
        uint32_t valid = (len == 32) ? 0xFFFFFFFFU : ((1U << len) - 1U);
        o0 = _mm_popcnt_u32(static_cast<uint32_t>(_mm256_movemask_epi8(_mm256_cmpeq_epi8(v, t0))) & valid);
        o1 = _mm_popcnt_u32(static_cast<uint32_t>(_mm256_movemask_epi8(_mm256_cmpeq_epi8(v, t1))) & valid);
        return;
    }

    __m256i a0 = _mm256_setzero_si256();
    __m256i a1 = _mm256_setzero_si256();
    __m256i b0 = _mm256_setzero_si256();
    __m256i b1 = _mm256_setzero_si256();
    size_t i = 0;
    for (; i + 64 <= len; i += 64) {
        __m256i v0 = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(ptr + i));
        __m256i v1 = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(ptr + i + 32));
        a0 = _mm256_sub_epi8(a0, _mm256_cmpeq_epi8(v0, t0));
        b0 = _mm256_sub_epi8(b0, _mm256_cmpeq_epi8(v1, t0));
        a1 = _mm256_sub_epi8(a1, _mm256_cmpeq_epi8(v0, t1));
        b1 = _mm256_sub_epi8(b1, _mm256_cmpeq_epi8(v1, t1));
    }
    if (i + 32 <= len) {
        __m256i v0 = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(ptr + i));
        a0 = _mm256_sub_epi8(a0, _mm256_cmpeq_epi8(v0, t0));
        a1 = _mm256_sub_epi8(a1, _mm256_cmpeq_epi8(v0, t1));
        i += 32;
    }
    o0 = avx2_hsum_epi8(_mm256_add_epi8(a0, b0));
    o1 = avx2_hsum_epi8(_mm256_add_epi8(a1, b1));
    if (i < len) {
        uint32_t valid = (1U << (len - i)) - 1U;
        __m256i v = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(ptr + i));
        o0 += _mm_popcnt_u32(static_cast<uint32_t>(_mm256_movemask_epi8(_mm256_cmpeq_epi8(v, t0))) & valid);
        o1 += _mm_popcnt_u32(static_cast<uint32_t>(_mm256_movemask_epi8(_mm256_cmpeq_epi8(v, t1))) & valid);
    }
}

static CGD_ALWAYS_INLINE bool simd_intersect_mask256(uint64_t common[4], const uint64_t other[4]) {
    __m256i vc = _mm256_and_si256(_mm256_loadu_si256(reinterpret_cast<const __m256i*>(common)),
                                  _mm256_loadu_si256(reinterpret_cast<const __m256i*>(other)));
    _mm256_storeu_si256(reinterpret_cast<__m256i*>(common), vc);
    return !_mm256_testz_si256(vc, vc);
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
    static constexpr int default_multi_threshold = 12;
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

    inline int range_ranks(size_t l, size_t r, uint8_t syms[256],
                           uint32_t out_rl[256], uint32_t out_rr[256]) const {
        if (__builtin_expect(l > r || n == 0, 0)) return 0;
        if (__builtin_expect(r >= n, 0)) r = n - 1;
        const size_t b_l = l / B_SIZE;
        const size_t b_r = r / B_SIZE;
        if (b_l == b_r) {
            const uint8_t* ptr = data.data();
            const size_t len = r - l + 1;
            if (len <= 16) {
                uint8_t tmp[16];
                for (size_t i = 0; i < len; ++i) {
                    const uint8_t v = ptr[l + i];
                    size_t p = i;
                    while (p > 0 && tmp[p - 1] > v) {
                        tmp[p] = tmp[p - 1];
                        --p;
                    }
                    tmp[p] = v;
                }
                int k = 0;
                for (size_t i = 0; i < len; ) {
                    const uint8_t b = tmp[i];
                    size_t j = i + 1;
                    while (j < len && tmp[j] == b) ++j;
                    const uint32_t rl = static_cast<uint32_t>(rank(b, l));
                    syms[k] = b;
                    out_rl[k] = rl;
                    out_rr[k] = rl + static_cast<uint32_t>(j - i);
                    ++k;
                    i = j;
                }
                return k;
            }
            uint16_t h[256] = {};
            for (size_t i = l; i <= r; ++i) h[ptr[i]]++;
            int k = 0;
            for (int b = 0; b < 256; ++b) {
                if (h[b]) syms[k++] = static_cast<uint8_t>(b);
            }
            if (k < default_multi_threshold) {
                for (int i = 0; i < k; ++i) {
                    const uint32_t rl = static_cast<uint32_t>(rank(syms[i], l));
                    out_rl[i] = rl;
                    out_rr[i] = rl + h[syms[i]];
                }
                return k;
            }
            alignas(32) uint32_t rl_all[256];
            rank_all_at(l, rl_all);
            for (int i = 0; i < k; ++i) {
                const uint8_t b = syms[i];
                out_rl[i] = rl_all[b];
                out_rr[i] = rl_all[b] + h[b];
            }
            return k;
        }
        alignas(32) uint32_t rl_all[256], rr_all[256];
        rank_all_at(l, rl_all);
        rank_all_at(r + 1, rr_all);
        int k = 0;
        for (int b = 0; b < 256; ++b) {
            if (rr_all[b] > rl_all[b]) {
                syms[k] = static_cast<uint8_t>(b);
                out_rl[k] = rl_all[b];
                out_rr[k] = rr_all[b];
                ++k;
            }
        }
        return k;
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

    inline bool exists_in_range(size_t l, size_t r, uint8_t target) const {
        if (__builtin_expect(l > r || n == 0, 0)) return false;
        if (r >= n) r = n - 1;
        if (l > r) return false;
        const size_t len = r - l + 1;
        const uint8_t* ptr = data.data();
        if (len < 2 * B_SIZE) {
            return simd_exists_byte_slice(ptr + l, len, target);
        }
        const size_t b_start = (l + B_SIZE - 1) / B_SIZE;
        const size_t b_end = (r + 1) / B_SIZE;
        if (b_end > b_start && block_count(b_end, target) > block_count(b_start, target)) {
            return true;
        }
        if (l < b_start * B_SIZE && simd_exists_byte_slice(ptr + l, b_start * B_SIZE - l, target)) {
            return true;
        }
        if (b_end * B_SIZE <= r && simd_exists_byte_slice(ptr + b_end * B_SIZE, r - b_end * B_SIZE + 1, target)) {
            return true;
        }
        return false;
    }

    inline void collect_present_first(size_t l, size_t r, uint64_t present[4]) const {
        if (__builtin_expect(l > r || n == 0, 0)) {
            present[0] = present[1] = present[2] = present[3] = 0;
            return;
        }
        if (r >= n) r = n - 1;
        if (r - l + 1 <= 48) {
            present[0] = present[1] = present[2] = present[3] = 0;
            const uint8_t* ptr = data.data();
            for (size_t i = l; i <= r; ++i) {
                uint8_t b = ptr[i];
                present[b >> 6] |= 1ULL << (b & 63);
            }
            return;
        }
        collect_present_bytes(l, r, present);
    }

    inline bool intersect_present_bytes(size_t l, size_t r, uint64_t common[4]) const {
        if (__builtin_expect(l > r || n == 0, 0)) {
            common[0] = common[1] = common[2] = common[3] = 0;
            return false;
        }
        if (r >= n) r = n - 1;
        if (l > r) {
            common[0] = common[1] = common[2] = common[3] = 0;
            return false;
        }
        const size_t len = r - l + 1;
        const uint8_t* ptr = data.data();

        // Case 1: Tiny interval -> direct bit-setting
        if (len <= 48) {
            alignas(32) uint64_t p[4] = {0, 0, 0, 0};
            for (size_t i = l; i <= r; ++i) {
                uint8_t b = ptr[i];
                p[b >> 6] |= 1ULL << (b & 63);
            }
            return simd_intersect_mask256(common, p);
        }

        const int pop = __builtin_popcountll(common[0]) + __builtin_popcountll(common[1]) +
                        __builtin_popcountll(common[2]) + __builtin_popcountll(common[3]);

        // Case 2: Sparse candidates (<= 4) -> test only those candidates
        if (pop <= 4) {
            uint8_t cands[4];
            int nc = 0;
            for (int w = 0; w < 4; ++w) {
                uint64_t m = common[w];
                while (m) {
                    int bit = __builtin_ctzll(m);
                    cands[nc++] = static_cast<uint8_t>(w * 64 + bit);
                    m &= m - 1;
                }
            }
            const size_t b_start = (l + B_SIZE - 1) / B_SIZE;
            const size_t b_end = (r + 1) / B_SIZE;
            uint32_t found = 0;
            if (b_end > b_start) {
                for (int t = 0; t < nc; ++t) {
                    if (block_count(b_end, cands[t]) > block_count(b_start, cands[t])) {
                        found |= (1U << t);
                    }
                }
            }
            const uint32_t all_found = (1U << nc) - 1U;
            if (found != all_found) {
                uint8_t miss[4];
                int miss_orig[4];
                int nm = 0;
                for (int t = 0; t < nc; ++t) {
                    if (!(found & (1U << t))) {
                        miss[nm] = cands[t];
                        miss_orig[nm] = t;
                        ++nm;
                    }
                }
                uint32_t mf = 0;
                if (b_end > b_start) {
                    if (l < b_start * B_SIZE) {
                        mf = simd_exists_multi_slice(ptr + l, b_start * B_SIZE - l, miss, nm, mf);
                    }
                    if (mf != ((1U << nm) - 1U) && b_end * B_SIZE <= r) {
                        mf = simd_exists_multi_slice(ptr + b_end * B_SIZE, r - b_end * B_SIZE + 1, miss, nm, mf);
                    }
                } else {
                    mf = simd_exists_multi_slice(ptr + l, len, miss, nm, 0);
                }
                for (int j = 0; j < nm; ++j) {
                    if (mf & (1U << j)) found |= (1U << miss_orig[j]);
                }
            }
            if (found == 0) {
                common[0] = common[1] = common[2] = common[3] = 0;
                return false;
            }
            if (found != all_found) {
                for (int t = 0; t < nc; ++t) {
                    if (!(found & (1U << t))) {
                        common[cands[t] >> 6] &= ~(1ULL << (cands[t] & 63));
                    }
                }
            }
            return true;
        }

        // Case 3: Medium interval (< 2*B_SIZE) -> seen[256] + SIMD pack + intersect
        if (len < 2 * B_SIZE) {
            alignas(32) uint8_t seen[256] = {};
            size_t i = l;
            for (; i + 4 <= r + 1; i += 4) {
                seen[ptr[i]] = 1;
                seen[ptr[i + 1]] = 1;
                seen[ptr[i + 2]] = 1;
                seen[ptr[i + 3]] = 1;
            }
            for (; i <= r; ++i) seen[ptr[i]] = 1;
            alignas(32) uint64_t p[4];
            pack_seen_mask(seen, p);
            return simd_intersect_mask256(common, p);
        }

        // Case 4: Wide interval (>= 2*B_SIZE) -> block-first + word-skipping + tail-skipping
        const size_t b_start = (l + B_SIZE - 1) / B_SIZE;
        const size_t b_end = (r + 1) / B_SIZE;
        alignas(32) uint64_t block_present[4] = {0, 0, 0, 0};

        if (b_end > b_start) {
            const size_t sb_start = (b_start * B_SIZE) / S_SIZE;
            const size_t sb_end = (b_end * B_SIZE) / S_SIZE;
            const uint16_t* b_s = blocks[b_start].count;
            const uint16_t* b_e = blocks[b_end].count;
#if defined(CGD_NO_AVX2)
            if (sb_start == sb_end) {
                for (int w = 0; w < 4; ++w) {
                    if (common[w] == 0) continue;
                    uint64_t word_mask = 0;
                    for (int j = 0; j < 8; ++j)
                        word_mask |= static_cast<uint64_t>(sse_diff_mask16x8(b_s, b_e, w * 64 + j * 8)) << (j * 8);
                    block_present[w] = word_mask;
                }
            } else {
                const uint32_t* sb_s = superblocks[sb_start].count;
                const uint32_t* sb_e = superblocks[sb_end].count;
                for (int w = 0; w < 4; ++w) {
                    if (common[w] == 0) continue;
                    uint64_t word_mask = 0;
                    for (int j = 0; j < 16; ++j)
                        word_mask |= static_cast<uint64_t>(sse_diff_mask32x4(sb_s, b_s, sb_e, b_e, w * 64 + j * 4)) << (j * 4);
                    block_present[w] = word_mask;
                }
            }
#else
            if (sb_start == sb_end) {
                for (int w = 0; w < 4; ++w) {
                    if (common[w] == 0) continue;
                    uint64_t word_mask = 0;
                    for (int j = 0; j < 4; ++j) {
                        int c = w * 64 + j * 16;
                        __m256i vs = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(b_s + c));
                        __m256i ve = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(b_e + c));
                        uint32_t m32 = ~static_cast<uint32_t>(_mm256_movemask_epi8(_mm256_cmpeq_epi16(vs, ve)));
                        word_mask |= static_cast<uint64_t>(_pext_u32(m32, 0x55555555U)) << (j * 16);
                    }
                    block_present[w] = word_mask;
                }
            } else {
                const uint32_t* sb_s = superblocks[sb_start].count;
                const uint32_t* sb_e = superblocks[sb_end].count;
                for (int w = 0; w < 4; ++w) {
                    if (common[w] == 0) continue;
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
                    block_present[w] = word_mask;
                }
            }
#endif
        }

        alignas(32) uint64_t miss_arr[4];
#if defined(CGD_NO_AVX2)
        for (int w = 0; w < 4; ++w) miss_arr[w] = common[w] & ~block_present[w];
        if ((miss_arr[0] | miss_arr[1] | miss_arr[2] | miss_arr[3]) == 0) return true;
#else
        __m256i vc = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(common));
        __m256i vb = _mm256_load_si256(reinterpret_cast<const __m256i*>(block_present));
        __m256i missing = _mm256_andnot_si256(vb, vc);
        if (_mm256_testz_si256(missing, missing)) return true;
        _mm256_store_si256(reinterpret_cast<__m256i*>(miss_arr), missing);
#endif

        const int n_miss = __builtin_popcountll(miss_arr[0]) + __builtin_popcountll(miss_arr[1]) +
                           __builtin_popcountll(miss_arr[2]) + __builtin_popcountll(miss_arr[3]);
        if (n_miss <= 4) {
            uint8_t miss_syms[4];
            int nm = 0;
            for (int w = 0; w < 4; ++w) {
                uint64_t m = miss_arr[w];
                while (m) {
                    int bit = __builtin_ctzll(m);
                    miss_syms[nm++] = static_cast<uint8_t>(w * 64 + bit);
                    m &= m - 1;
                }
            }
            uint32_t mf = 0;
            if (l < b_start * B_SIZE) {
                mf = simd_exists_multi_slice(ptr + l, b_start * B_SIZE - l, miss_syms, nm, mf);
            }
            if (mf != ((1U << nm) - 1U) && b_end * B_SIZE <= r) {
                mf = simd_exists_multi_slice(ptr + b_end * B_SIZE, r - b_end * B_SIZE + 1, miss_syms, nm, mf);
            }
            for (int j = 0; j < nm; ++j) {
                if (!(mf & (1U << j))) {
                    common[miss_syms[j] >> 6] &= ~(1ULL << (miss_syms[j] & 63));
                }
            }
            return (common[0] | common[1] | common[2] | common[3]) != 0;
        }

        alignas(32) uint8_t seen[256] = {};
        for (size_t i = l; i < b_start * B_SIZE; ++i) seen[ptr[i]] = 1;
        for (size_t i = b_end * B_SIZE; i <= r; ++i) seen[ptr[i]] = 1;
        alignas(32) uint64_t tail_present[4];
        pack_seen_mask(seen, tail_present);
        for (int w = 0; w < 4; ++w) block_present[w] |= tail_present[w];
        return simd_intersect_mask256(common, block_present);
    }

    inline void rank_multi_at(size_t pos, const uint8_t* syms, int m, uint32_t* out) const {
        if (__builtin_expect(pos == 0 || n == 0, 0)) {
            std::memset(out, 0, static_cast<size_t>(m) * sizeof(uint32_t));
            return;
        }
        if (__builtin_expect(pos > n, 0)) pos = n;

        const size_t b_idx = pos / B_SIZE;
        const size_t block_start = b_idx * B_SIZE;
        const size_t offset = pos - block_start;
        const bool backward = (offset > B_SIZE / 2 && (b_idx + 1) * B_SIZE <= n);

        const uint8_t* ptr;
        size_t scan_len;
        const uint32_t* sb_cnt;
        const uint16_t* b_cnt;
        if (backward) {
            const size_t next_b = b_idx + 1;
            const size_t next_pos = next_b * B_SIZE;
            ptr = data.data() + pos;
            scan_len = next_pos - pos;
            sb_cnt = superblocks[next_pos / S_SIZE].count;
            b_cnt = blocks[next_b].count;
        } else {
            ptr = data.data() + block_start;
            scan_len = offset;
            sb_cnt = superblocks[pos / S_SIZE].count;
            b_cnt = blocks[b_idx].count;
        }

        int t = 0;
        for (; t + 4 <= m; t += 4) {
            uint32_t cnt[4];
            simd_count_bytes_multi4(ptr, scan_len, syms + t, cnt);
            for (int j = 0; j < 4; ++j) {
                uint8_t c = syms[t + j];
                uint32_t base = sb_cnt[c] + b_cnt[c];
                out[t + j] = backward ? (base - cnt[j]) : (base + cnt[j]);
            }
        }
        if (t + 2 <= m) {
            uint32_t c0, c1;
            simd_count_bytes_multi2(ptr, scan_len, syms[t], syms[t + 1], c0, c1);
            uint32_t base0 = sb_cnt[syms[t]] + b_cnt[syms[t]];
            uint32_t base1 = sb_cnt[syms[t + 1]] + b_cnt[syms[t + 1]];
            out[t] = backward ? (base0 - c0) : (base0 + c0);
            out[t + 1] = backward ? (base1 - c1) : (base1 + c1);
            t += 2;
        }
        if (t < m) {
            uint8_t c = syms[t];
            uint32_t base = sb_cnt[c] + b_cnt[c];
            uint32_t cnt = (scan_len > 0) ? count_bytes(ptr, scan_len, c) : 0;
            out[t] = backward ? (base - cnt) : (base + cnt);
        }
    }

    inline void rank_pair_multi(size_t l, size_t r_plus_1, const uint8_t* syms, int m,
                                uint32_t* out_l, uint32_t* out_r) const {
        rank_multi_at(l, syms, m, out_l);
        if (__builtin_expect(l >= r_plus_1, 0)) {
            std::memcpy(out_r, out_l, static_cast<size_t>(m) * sizeof(uint32_t));
            return;
        }
        if (r_plus_1 > n) r_plus_1 = n;
        const size_t span = r_plus_1 - l;
        const size_t offset_r = r_plus_1 % B_SIZE;
        const size_t dist_r = std::min(offset_r, B_SIZE - offset_r);

        if (span <= 1024 && (l / B_SIZE == (r_plus_1 - 1) / B_SIZE || span <= dist_r)) {
            const uint8_t* ptr = data.data() + l;
            int t = 0;
            for (; t + 4 <= m; t += 4) {
                uint32_t cnt[4];
                simd_count_bytes_multi4(ptr, span, syms + t, cnt);
                for (int j = 0; j < 4; ++j) out_r[t + j] = out_l[t + j] + cnt[j];
            }
            if (t + 2 <= m) {
                uint32_t c0, c1;
                simd_count_bytes_multi2(ptr, span, syms[t], syms[t + 1], c0, c1);
                out_r[t] = out_l[t] + c0;
                out_r[t + 1] = out_l[t + 1] + c1;
                t += 2;
            }
            if (t < m) {
                out_r[t] = out_l[t] + count_bytes(ptr, span, syms[t]);
            }
            return;
        }
        rank_multi_at(r_plus_1, syms, m, out_r);
    }

    inline void rank_pair_all(size_t l, size_t r_plus_1, uint32_t out_l[256], uint32_t out_r[256]) const {
        rank_all_at(l, out_l);
        if (__builtin_expect(l >= r_plus_1, 0)) {
            std::memcpy(out_r, out_l, 256 * sizeof(uint32_t));
            return;
        }
        if (r_plus_1 > n) r_plus_1 = n;
        const size_t span = r_plus_1 - l;
        const size_t offset_r = r_plus_1 % B_SIZE;
        const size_t dist_r = std::min(offset_r, B_SIZE - offset_r);
        if (span <= dist_r && span <= 512) {
            std::memcpy(out_r, out_l, 256 * sizeof(uint32_t));
            const uint8_t* ptr = data.data();
            for (size_t i = l; i < r_plus_1; ++i) out_r[ptr[i]]++;
            return;
        }
        rank_all_at(r_plus_1, out_r);
    }

    inline void prefetch_data_at(size_t pos) const {
        if (pos < n) __builtin_prefetch(data.data() + pos, 0, 0);
    }

    inline void prefetch_payload_at(size_t pos, bool is_range) const {
        if (pos < n) {
            __builtin_prefetch(data.data() + pos, 0, 0);
            if (is_range) __builtin_prefetch(&blocks[pos / B_SIZE], 0, 1);
        }
    }

    inline void prefetch_rank_endpoints(size_t l, size_t r_plus_1) const {
        auto pf = [&](size_t pos) {
            if (pos == 0 || pos > n) return;
            const size_t b_idx = pos / B_SIZE;
            const size_t offset = pos - b_idx * B_SIZE;
            const bool backward = (offset > B_SIZE / 2 && (b_idx + 1) * B_SIZE <= n);
            const uint8_t* dp = backward ? (data.data() + pos) : (data.data() + b_idx * B_SIZE);
            __builtin_prefetch(dp, 0, 0);
            __builtin_prefetch(dp + 64, 0, 0);
            __builtin_prefetch(&blocks[backward ? b_idx + 1 : b_idx], 0, 1);
        };
        pf(l);
        pf(r_plus_1);
    }

    size_t space_bytes() const {
        return data.size() + superblocks.size() * sizeof(Superblock) + blocks.size() * sizeof(Block);
    }

    static CGD_ALWAYS_INLINE void scan_avx2_8buckets(const uint8_t* ptr, size_t len, size_t shift,
                                                     size_t num_buckets, uint64_t* res) {
        if (len == 0 || num_buckets == 0) return;
#if defined(CGD_NO_AVX2)
        const __m128i mask = _mm_set1_epi8(static_cast<char>(0xFFU << shift));
        const __m128i zero = _mm_setzero_si128();
        const __m128i t0 = _mm_set1_epi8(static_cast<char>(0U << shift));
        const __m128i t1 = _mm_set1_epi8(static_cast<char>(1U << shift));
        const __m128i t2 = _mm_set1_epi8(static_cast<char>(2U << shift));
        const __m128i t3 = _mm_set1_epi8(static_cast<char>(3U << shift));
        const __m128i t4 = _mm_set1_epi8(static_cast<char>(4U << shift));
        const __m128i t5 = _mm_set1_epi8(static_cast<char>(5U << shift));
        const __m128i t6 = _mm_set1_epi8(static_cast<char>(6U << shift));
        const __m128i t7 = _mm_set1_epi8(static_cast<char>(7U << shift));

        uint64_t totals[8] = {0};
        size_t i = 0;

        while (i + 16 <= len) {
            __m128i a0 = zero, a1 = zero, a2 = zero, a3 = zero;
            __m128i a4 = zero, a5 = zero, a6 = zero, a7 = zero;
            size_t batch_end = std::min(len & ~size_t(15), i + 128 * 16);
            for (; i < batch_end; i += 16) {
                __m128i v = _mm_loadu_si128(reinterpret_cast<const __m128i*>(ptr + i));
                __m128i b = _mm_and_si128(v, mask);
                a0 = _mm_sub_epi8(a0, _mm_cmpeq_epi8(b, t0));
                a1 = _mm_sub_epi8(a1, _mm_cmpeq_epi8(b, t1));
                a2 = _mm_sub_epi8(a2, _mm_cmpeq_epi8(b, t2));
                a3 = _mm_sub_epi8(a3, _mm_cmpeq_epi8(b, t3));
                a4 = _mm_sub_epi8(a4, _mm_cmpeq_epi8(b, t4));
                a5 = _mm_sub_epi8(a5, _mm_cmpeq_epi8(b, t5));
                a6 = _mm_sub_epi8(a6, _mm_cmpeq_epi8(b, t6));
                a7 = _mm_sub_epi8(a7, _mm_cmpeq_epi8(b, t7));
            }
            auto hsum = [&](const __m128i& acc) -> uint64_t {
                __m128i s = _mm_sad_epu8(acc, zero);
                return static_cast<uint64_t>(_mm_cvtsi128_si64(s)) +
                       static_cast<uint64_t>(_mm_extract_epi64(s, 1));
            };
            totals[0] += hsum(a0);
            totals[1] += hsum(a1);
            totals[2] += hsum(a2);
            totals[3] += hsum(a3);
            totals[4] += hsum(a4);
            totals[5] += hsum(a5);
            totals[6] += hsum(a6);
            totals[7] += hsum(a7);
        }

        if (i < len) {
            size_t rem = len - i;
            uint32_t valid_mask = (1U << rem) - 1U;
            __m128i v = _mm_loadu_si128(reinterpret_cast<const __m128i*>(ptr + i));
            __m128i b = _mm_and_si128(v, mask);
            totals[0] += sse_popcnt32(static_cast<uint32_t>(_mm_movemask_epi8(_mm_cmpeq_epi8(b, t0))) & valid_mask);
            totals[1] += sse_popcnt32(static_cast<uint32_t>(_mm_movemask_epi8(_mm_cmpeq_epi8(b, t1))) & valid_mask);
            totals[2] += sse_popcnt32(static_cast<uint32_t>(_mm_movemask_epi8(_mm_cmpeq_epi8(b, t2))) & valid_mask);
            totals[3] += sse_popcnt32(static_cast<uint32_t>(_mm_movemask_epi8(_mm_cmpeq_epi8(b, t3))) & valid_mask);
            totals[4] += sse_popcnt32(static_cast<uint32_t>(_mm_movemask_epi8(_mm_cmpeq_epi8(b, t4))) & valid_mask);
            totals[5] += sse_popcnt32(static_cast<uint32_t>(_mm_movemask_epi8(_mm_cmpeq_epi8(b, t5))) & valid_mask);
            totals[6] += sse_popcnt32(static_cast<uint32_t>(_mm_movemask_epi8(_mm_cmpeq_epi8(b, t6))) & valid_mask);
            totals[7] += sse_popcnt32(static_cast<uint32_t>(_mm_movemask_epi8(_mm_cmpeq_epi8(b, t7))) & valid_mask);
        }

        const size_t limit = std::min<size_t>(8, num_buckets);
        for (size_t k = 0; k < limit; ++k) res[k] += totals[k];
#else
        const __m256i mask = _mm256_set1_epi8(static_cast<char>(0xFFU << shift));
        const __m256i zero = _mm256_setzero_si256();
        const __m256i t0 = _mm256_set1_epi8(static_cast<char>(0U << shift));
        const __m256i t1 = _mm256_set1_epi8(static_cast<char>(1U << shift));
        const __m256i t2 = _mm256_set1_epi8(static_cast<char>(2U << shift));
        const __m256i t3 = _mm256_set1_epi8(static_cast<char>(3U << shift));
        const __m256i t4 = _mm256_set1_epi8(static_cast<char>(4U << shift));
        const __m256i t5 = _mm256_set1_epi8(static_cast<char>(5U << shift));
        const __m256i t6 = _mm256_set1_epi8(static_cast<char>(6U << shift));
        const __m256i t7 = _mm256_set1_epi8(static_cast<char>(7U << shift));

        uint64_t totals[8] = {0};
        size_t i = 0;

        while (i + 32 <= len) {
            __m256i a0 = zero, a1 = zero, a2 = zero, a3 = zero;
            __m256i a4 = zero, a5 = zero, a6 = zero, a7 = zero;
            size_t batch_end = std::min(len & ~size_t(31), i + 128 * 32);
            for (; i < batch_end; i += 32) {
                __m256i v = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(ptr + i));
                __m256i b = _mm256_and_si256(v, mask);
                a0 = _mm256_sub_epi8(a0, _mm256_cmpeq_epi8(b, t0));
                a1 = _mm256_sub_epi8(a1, _mm256_cmpeq_epi8(b, t1));
                a2 = _mm256_sub_epi8(a2, _mm256_cmpeq_epi8(b, t2));
                a3 = _mm256_sub_epi8(a3, _mm256_cmpeq_epi8(b, t3));
                a4 = _mm256_sub_epi8(a4, _mm256_cmpeq_epi8(b, t4));
                a5 = _mm256_sub_epi8(a5, _mm256_cmpeq_epi8(b, t5));
                a6 = _mm256_sub_epi8(a6, _mm256_cmpeq_epi8(b, t6));
                a7 = _mm256_sub_epi8(a7, _mm256_cmpeq_epi8(b, t7));
            }
            auto hsum = [&](const __m256i& acc) -> uint64_t {
                __m256i s = _mm256_sad_epu8(acc, zero);
                return static_cast<uint64_t>(_mm256_extract_epi64(s, 0)) +
                       static_cast<uint64_t>(_mm256_extract_epi64(s, 1)) +
                       static_cast<uint64_t>(_mm256_extract_epi64(s, 2)) +
                       static_cast<uint64_t>(_mm256_extract_epi64(s, 3));
            };
            totals[0] += hsum(a0);
            totals[1] += hsum(a1);
            totals[2] += hsum(a2);
            totals[3] += hsum(a3);
            totals[4] += hsum(a4);
            totals[5] += hsum(a5);
            totals[6] += hsum(a6);
            totals[7] += hsum(a7);
        }

        if (i < len) {
            size_t rem = len - i;
            uint32_t valid_mask = (1U << rem) - 1U;
            __m256i v = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(ptr + i));
            __m256i b = _mm256_and_si256(v, mask);
            totals[0] += __builtin_popcount(static_cast<uint32_t>(_mm256_movemask_epi8(_mm256_cmpeq_epi8(b, t0))) & valid_mask);
            totals[1] += __builtin_popcount(static_cast<uint32_t>(_mm256_movemask_epi8(_mm256_cmpeq_epi8(b, t1))) & valid_mask);
            totals[2] += __builtin_popcount(static_cast<uint32_t>(_mm256_movemask_epi8(_mm256_cmpeq_epi8(b, t2))) & valid_mask);
            totals[3] += __builtin_popcount(static_cast<uint32_t>(_mm256_movemask_epi8(_mm256_cmpeq_epi8(b, t3))) & valid_mask);
            totals[4] += __builtin_popcount(static_cast<uint32_t>(_mm256_movemask_epi8(_mm256_cmpeq_epi8(b, t4))) & valid_mask);
            totals[5] += __builtin_popcount(static_cast<uint32_t>(_mm256_movemask_epi8(_mm256_cmpeq_epi8(b, t5))) & valid_mask);
            totals[6] += __builtin_popcount(static_cast<uint32_t>(_mm256_movemask_epi8(_mm256_cmpeq_epi8(b, t6))) & valid_mask);
            totals[7] += __builtin_popcount(static_cast<uint32_t>(_mm256_movemask_epi8(_mm256_cmpeq_epi8(b, t7))) & valid_mask);
        }

        const size_t limit = std::min<size_t>(8, num_buckets);
        for (size_t k = 0; k < limit; ++k) res[k] += totals[k];
#endif
    }

    inline void count_buckets_in_slice(size_t left, size_t right, size_t shift,
                                       size_t num_buckets, uint64_t* res) const {
        if (__builtin_expect(left > right || n == 0, 0)) return;
        const uint8_t* ptr = data.data();
        const uint64_t len = right - left + 1;
        if (len < 2 * B_SIZE) {
            scan_avx2_8buckets(ptr + left, len, shift, num_buckets, res);
            return;
        }

        const size_t b_start = (left + B_SIZE - 1) / B_SIZE;
        const size_t b_end = (right + 1) / B_SIZE;
        scan_avx2_8buckets(ptr + left, b_start * B_SIZE - left, shift, num_buckets, res);
        scan_avx2_8buckets(ptr + b_end * B_SIZE, right + 1 - b_end * B_SIZE, shift, num_buckets, res);

        if (b_end > b_start) {
            const size_t sb_start = (b_start * B_SIZE) / S_SIZE;
            const size_t sb_end = (b_end * B_SIZE) / S_SIZE;
            const size_t span = size_t(1) << shift;
            const size_t limit = std::min<size_t>(8, num_buckets);
            const uint32_t* sb_s = superblocks[sb_start].count;
            const uint32_t* sb_e = superblocks[sb_end].count;
            const uint16_t* b_s = blocks[b_start].count;
            const uint16_t* b_e = blocks[b_end].count;
#if defined(CGD_NO_AVX2)
            for (size_t p = 0; p < limit; ++p) {
                size_t c_lo = p << shift;
                size_t c_hi = std::min<size_t>(256, c_lo + span);
                uint64_t acc = 0;
                for (size_t c = c_lo; c < c_hi; ++c) {
                    acc += (sb_e[c] + b_e[c]) - (sb_s[c] + b_s[c]);
                }
                res[p] += acc;
            }
#else
            auto hsum32 = [](const __m256i& v) -> uint64_t {
                __m128i lo = _mm256_castsi256_si128(v);
                __m128i hi = _mm256_extracti128_si256(v, 1);
                __m128i s = _mm_add_epi32(lo, hi);
                __m128i s64 = _mm_add_epi64(_mm_cvtepu32_epi64(s), _mm_cvtepu32_epi64(_mm_srli_si128(s, 8)));
                return static_cast<uint64_t>(_mm_extract_epi64(s64, 0)) +
                       static_cast<uint64_t>(_mm_extract_epi64(s64, 1));
            };
            for (size_t p = 0; p < limit; ++p) {
                size_t c_lo = p << shift;
                size_t c_hi = std::min<size_t>(256, c_lo + span);
                uint64_t acc = 0;
                size_t c = c_lo;
                if (c_lo + 8 <= c_hi) {
                    __m256i vsum = _mm256_setzero_si256();
                    for (; c + 8 <= c_hi; c += 8) {
                        __m256i cs = _mm256_add_epi32(
                            _mm256_loadu_si256(reinterpret_cast<const __m256i*>(sb_s + c)),
                            _mm256_cvtepu16_epi32(_mm_loadu_si128(reinterpret_cast<const __m128i*>(b_s + c))));
                        __m256i ce = _mm256_add_epi32(
                            _mm256_loadu_si256(reinterpret_cast<const __m256i*>(sb_e + c)),
                            _mm256_cvtepu16_epi32(_mm_loadu_si128(reinterpret_cast<const __m128i*>(b_e + c))));
                        vsum = _mm256_add_epi32(vsum, _mm256_sub_epi32(ce, cs));
                    }
                    acc = hsum32(vsum);
                }
                for (; c < c_hi; ++c) {
                    acc += (sb_e[c] + b_e[c]) - (sb_s[c] + b_s[c]);
                }
                res[p] += acc;
            }
#endif
        }
    }

    inline void count_histogram_in_slice(size_t left, size_t right, uint32_t counts[256]) const {
        if (__builtin_expect(left > right || n == 0, 0)) return;
        const uint64_t len = right - left + 1;
        const uint8_t* ptr = data.data();
        if (len < 2 * B_SIZE) {
            for (uint64_t i = left; i <= right; ++i) counts[ptr[i]]++;
            return;
        }
        const size_t b_start = (left + B_SIZE - 1) / B_SIZE;
        const size_t b_end = (right + 1) / B_SIZE;
        for (size_t i = left; i < b_start * B_SIZE; ++i) counts[ptr[i]]++;
        for (size_t i = b_end * B_SIZE; i <= right; ++i) counts[ptr[i]]++;
        if (b_end > b_start) {
            const size_t sb_start = (b_start * B_SIZE) / S_SIZE;
            const size_t sb_end = (b_end * B_SIZE) / S_SIZE;
            for (int c = 0; c < 256; ++c) {
                uint32_t c_start = superblocks[sb_start].count[c] + blocks[b_start].count[c];
                uint32_t c_end = superblocks[sb_end].count[c] + blocks[b_end].count[c];
                counts[c] += (c_end - c_start);
            }
        }
    }
};

// =============================================================================
// CompressedByteRank: Structured Adaptive Blocks + Tight-Alphabet Metadata
// =============================================================================
template <size_t B_SIZE = 4096, size_t S_SIZE = 65536>
class CompressedByteRank {
    static_assert(B_SIZE >= 64 && B_SIZE % 64 == 0 && S_SIZE % B_SIZE == 0 && S_SIZE <= 65536,
                  "Invalid B_SIZE / S_SIZE configuration for CompressedByteRank");

    static constexpr size_t W64 = B_SIZE / 64;
    static constexpr size_t PLANE_BYTES = B_SIZE / 8;

    enum Mode : uint8_t {
        MODE_CONST = 0,
        MODE_TOP1 = 1,
        MODE_TOP3 = 2,
        MODE_TOP7 = 3,
        MODE_SOARLE = 4,
        MODE_RAW = 5
    };

private:
    static CGD_ALWAYS_INLINE uint16_t load_u16(const uint8_t* p) {
        uint16_t v;
        std::memcpy(&v, p, sizeof(v));
        return v;
    }

    static CGD_ALWAYS_INLINE void store_u16(uint8_t* p, uint16_t v) {
        std::memcpy(p, &v, sizeof(v));
    }

    static CGD_ALWAYS_INLINE uint16_t soarle_find_run(const uint8_t* ends, uint16_t R, uint16_t off) {
        if (R <= 64) {
#if defined(CGD_NO_AVX2)
            const __m128i off_v = _mm_set1_epi16(static_cast<int16_t>(off));
            for (uint16_t base = 0; base < R; base += 8) {
                __m128i v = _mm_loadu_si128(reinterpret_cast<const __m128i*>(ends + static_cast<size_t>(base) * 2));
                uint32_t m8 = static_cast<uint32_t>(
                    _mm_movemask_epi8(_mm_packs_epi16(_mm_cmpgt_epi16(v, off_v), _mm_setzero_si128()))) & 0xFFU;
                if (base + 8 > R) m8 &= (1U << (R - base)) - 1U;
                if (m8) return static_cast<uint16_t>(base + __builtin_ctz(m8));
            }
            return static_cast<uint16_t>(R - 1);
#else
            const __m256i off_v = _mm256_set1_epi16(static_cast<int16_t>(off));
            for (uint16_t base = 0; base < R; base += 16) {
                __m256i v = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(ends + static_cast<size_t>(base) * 2));
                uint32_t m32 = static_cast<uint32_t>(_mm256_movemask_epi8(_mm256_cmpgt_epi16(v, off_v)));
                uint32_t m16 = _pext_u32(m32, 0x55555555U);
                if (base + 16 > R) m16 &= (1U << (R - base)) - 1U;
                if (m16) return static_cast<uint16_t>(base + __builtin_ctz(m16));
            }
            return static_cast<uint16_t>(R - 1);
#endif
        }
        uint16_t lo = 0, hi = static_cast<uint16_t>(R - 1);
        while (lo < hi) {
            uint16_t mid = static_cast<uint16_t>((lo + hi) >> 1);
            if (load_u16(ends + static_cast<size_t>(mid) * 2) <= off) {
                lo = static_cast<uint16_t>(mid + 1);
            } else {
                hi = mid;
            }
        }
        return lo;
    }

    static CGD_ALWAYS_INLINE uint64_t load_u64(const uint8_t* p) {
        uint64_t v;
        std::memcpy(&v, p, sizeof(v));
        return v;
    }

    static CGD_ALWAYS_INLINE void store_u64(uint8_t* p, uint64_t v) {
        std::memcpy(p, &v, sizeof(v));
    }

#if defined(CGD_NO_AVX2)
    static CGD_ALWAYS_INLINE uint32_t count_bytes(const uint8_t* ptr, size_t len, uint8_t c) {
        return sse_count_bytes(ptr, len, c);
    }
    static CGD_ALWAYS_INLINE size_t select_bytes(const uint8_t* ptr, size_t len, uint8_t c, uint32_t rem) {
        return sse_select_bytes(ptr, len, c, rem);
    }
    static CGD_ALWAYS_INLINE uint32_t raw_min_ge(const uint8_t* ptr, size_t len, uint8_t min_target) {
        return sse_raw_min_ge(ptr, len, min_target);
    }
#else
    static CGD_ALWAYS_INLINE uint32_t count_bytes(const uint8_t* ptr, size_t len, uint8_t c) {
        return count_bytes_avx2(ptr, len, _mm256_set1_epi8(static_cast<char>(c)));
    }
    static CGD_ALWAYS_INLINE size_t select_bytes(const uint8_t* ptr, size_t len, uint8_t c, uint32_t rem) {
        return select_bytes_avx2(ptr, len, c, rem);
    }
    static CGD_ALWAYS_INLINE uint32_t raw_min_ge(const uint8_t* ptr, size_t len, uint8_t min_target) {
        return raw_min_ge_avx2(ptr, len, min_target);
    }
    static CGD_ALWAYS_INLINE uint32_t count_bytes_avx2(const uint8_t* ptr, size_t len, __m256i tgt) {
        if (len == 0) return 0;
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
        uint32_t total = static_cast<uint32_t>(_mm256_extract_epi64(sums, 0) + _mm256_extract_epi64(sums, 1) +
                                               _mm256_extract_epi64(sums, 2) + _mm256_extract_epi64(sums, 3));
        if (i < len) {
            size_t rem = len - i;
            __m256i chunk = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(ptr + i));
            uint32_t mask = _mm256_movemask_epi8(_mm256_cmpeq_epi8(chunk, tgt));
            total += _mm_popcnt_u32(mask & ((1U << rem) - 1));
        }
        return total;
    }

    static CGD_ALWAYS_INLINE size_t select_bytes_avx2(const uint8_t* ptr, size_t len, uint8_t c, uint32_t rem) {
        size_t pos = 0;
        __m256i tgt = _mm256_set1_epi8(static_cast<char>(c));
        while (pos + 32 <= len) {
            __m256i chunk = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(ptr + pos));
            uint32_t mask = _mm256_movemask_epi8(_mm256_cmpeq_epi8(chunk, tgt));
            uint32_t pop = _mm_popcnt_u32(mask);
            if (rem < pop) {
                return pos + __builtin_ctz(_pdep_u32(1U << rem, mask));
            }
            rem -= pop;
            pos += 32;
        }
        while (pos < len) {
            if (ptr[pos] == c) {
                if (rem == 0) return pos;
                rem--;
            }
            pos++;
        }
        return len;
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

    static CGD_ALWAYS_INLINE uint32_t raw_min_ge_avx2(const uint8_t* ptr, size_t len, uint8_t min_target) {
        if (len == 0) return 256;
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
    }
#endif

    template <uint8_t MODE>
    static CGD_ALWAYS_INLINE uint64_t plane_word_t(const uint8_t* planes, size_t w, uint64_t m0, uint64_t m1, uint64_t m2) {
        if constexpr (MODE == MODE_TOP1) {
            return load_u64(planes + w * 8) ^ m0;
        } else if constexpr (MODE == MODE_TOP3) {
            const uint8_t* wp = planes + w * 16;
            return (load_u64(wp) ^ m0) & (load_u64(wp + 8) ^ m1);
        } else {
            const uint8_t* wp = planes + w * 24;
            return (load_u64(wp) ^ m0) & (load_u64(wp + 8) ^ m1) & (load_u64(wp + 16) ^ m2);
        }
    }

    template <uint8_t MODE>
    static CGD_ALWAYS_INLINE uint32_t plane_count_slice_t(const uint8_t* planes, size_t s, size_t e, uint8_t code) {
        if (s >= e) return 0;
        const uint64_t m0 = (code & 1) ? 0ULL : ~0ULL;
        const uint64_t m1 = (code & 2) ? 0ULL : ~0ULL;
        const uint64_t m2 = (code & 4) ? 0ULL : ~0ULL;
        const size_t w_start = s >> 6;
        const size_t w_end = (e - 1) >> 6;
        const uint64_t first_mask = ~0ULL << (s & 63);
        const uint64_t last_mask = ~0ULL >> ((64 - (e & 63)) & 63);
        if (w_start == w_end) {
            return static_cast<uint32_t>(_mm_popcnt_u64(plane_word_t<MODE>(planes, w_start, m0, m1, m2) & first_mask & last_mask));
        }
        uint32_t total = static_cast<uint32_t>(_mm_popcnt_u64(plane_word_t<MODE>(planes, w_start, m0, m1, m2) & first_mask));
        for (size_t w = w_start + 1; w < w_end; ++w) {
            total += static_cast<uint32_t>(_mm_popcnt_u64(plane_word_t<MODE>(planes, w, m0, m1, m2)));
        }
        total += static_cast<uint32_t>(_mm_popcnt_u64(plane_word_t<MODE>(planes, w_end, m0, m1, m2) & last_mask));
        return total;
    }

    static CGD_ALWAYS_INLINE uint32_t plane_count_slice(uint8_t mode, const uint8_t* planes,
                                                        size_t s, size_t e, uint8_t code) {
        if (mode == MODE_TOP1) return plane_count_slice_t<MODE_TOP1>(planes, s, e, code);
        if (mode == MODE_TOP3) return plane_count_slice_t<MODE_TOP3>(planes, s, e, code);
        return plane_count_slice_t<MODE_TOP7>(planes, s, e, code);
    }

    template <uint8_t MODE>
    static CGD_ALWAYS_INLINE bool plane_any_in_slice_t(const uint8_t* planes, size_t s, size_t e, uint8_t code) {
        if (s >= e) return false;
        const uint64_t m0 = (code & 1) ? 0ULL : ~0ULL;
        const uint64_t m1 = (code & 2) ? 0ULL : ~0ULL;
        const uint64_t m2 = (code & 4) ? 0ULL : ~0ULL;
        const size_t w_start = s >> 6;
        const size_t w_end = (e - 1) >> 6;
        const uint64_t first_mask = ~0ULL << (s & 63);
        const uint64_t last_mask = ~0ULL >> ((64 - (e & 63)) & 63);
        if (w_start == w_end) {
            return (plane_word_t<MODE>(planes, w_start, m0, m1, m2) & first_mask & last_mask) != 0;
        }
        if ((plane_word_t<MODE>(planes, w_start, m0, m1, m2) & first_mask) != 0) return true;
        for (size_t w = w_start + 1; w < w_end; ++w) {
            if (plane_word_t<MODE>(planes, w, m0, m1, m2) != 0) return true;
        }
        return (plane_word_t<MODE>(planes, w_end, m0, m1, m2) & last_mask) != 0;
    }

    static CGD_ALWAYS_INLINE bool plane_any_in_slice(uint8_t mode, const uint8_t* planes,
                                                     size_t s, size_t e, uint8_t code) {
        if (mode == MODE_TOP1) return plane_any_in_slice_t<MODE_TOP1>(planes, s, e, code);
        if (mode == MODE_TOP3) return plane_any_in_slice_t<MODE_TOP3>(planes, s, e, code);
        return plane_any_in_slice_t<MODE_TOP7>(planes, s, e, code);
    }

    template <uint8_t MODE>
    static CGD_ALWAYS_INLINE size_t plane_select_t(const uint8_t* planes, uint8_t code, uint32_t rem) {
        const uint64_t m0 = (code & 1) ? 0ULL : ~0ULL;
        const uint64_t m1 = (code & 2) ? 0ULL : ~0ULL;
        const uint64_t m2 = (code & 4) ? 0ULL : ~0ULL;
        for (size_t w = 0; w < W64; ++w) {
            uint64_t mask = plane_word_t<MODE>(planes, w, m0, m1, m2);
            uint32_t pop = static_cast<uint32_t>(_mm_popcnt_u64(mask));
            if (rem < pop) {
#if defined(CGD_NO_AVX2)
                return w * 64 + sse_select_in_word64(mask, rem);
#else
                return w * 64 + static_cast<size_t>(__builtin_ctzll(_pdep_u64(1ULL << rem, mask)));
#endif
            }
            rem -= pop;
        }
        return B_SIZE;
    }

    static CGD_ALWAYS_INLINE size_t plane_select(uint8_t mode, const uint8_t* planes, uint8_t code, uint32_t rem) {
        if (mode == MODE_TOP1) return plane_select_t<MODE_TOP1>(planes, code, rem);
        if (mode == MODE_TOP3) return plane_select_t<MODE_TOP3>(planes, code, rem);
        return plane_select_t<MODE_TOP7>(planes, code, rem);
    }

    static CGD_ALWAYS_INLINE int find_in_palette(const uint8_t* pal, uint8_t num_pal, uint8_t c) {
        __m128i pv = _mm_loadu_si128(reinterpret_cast<const __m128i*>(pal));
        __m128i tv = _mm_set1_epi8(static_cast<char>(c));
        uint32_t mask = static_cast<uint32_t>(_mm_movemask_epi8(_mm_cmpeq_epi8(pv, tv))) & ((1U << num_pal) - 1U);
        return mask ? __builtin_ctz(mask) : -1;
    }

    inline const uint32_t* sb_ptr(size_t sb) const { return superblocks.data() + sb * sigma; }
    inline const uint16_t* blk_ptr(size_t b) const { return blocks.data() + b * sigma; }

    inline uint8_t block_mode(size_t b) const { return static_cast<uint8_t>(blk_rel_meta[b] & 7U); }
    inline const uint8_t* block_begin(size_t b) const {
        return payload.data() + sb_payload_off[(b * B_SIZE) / S_SIZE] + (blk_rel_meta[b] & 0xFFF8U);
    }

    // Count occurrences of c in [s, e) within block b (0 <= s <= e <= B_SIZE)
    inline uint32_t count_in_block_slice(size_t b, size_t s, size_t e, uint8_t c) const {
        if (s >= e) return 0;
        const uint8_t mode = block_mode(b);
        const uint8_t* p = block_begin(b);

        if (mode == MODE_CONST) {
            return (p[0] == c) ? static_cast<uint32_t>(e - s) : 0U;
        }
        if (mode == MODE_RAW) {
            return count_bytes(p + s, e - s, c);
        }
        if (mode <= MODE_TOP7) {
            const uint8_t num_pal = static_cast<uint8_t>((1U << mode) - 1U);
            const uint8_t esc_code = num_pal;
            const uint8_t* planes = p + num_pal;
            int k = find_in_palette(p, num_pal, c);
            if (k >= 0) {
                return plane_count_slice(mode, planes, s, e, static_cast<uint8_t>(k));
            }
            const uint8_t* exc_hdr = planes + static_cast<size_t>(mode) * PLANE_BYTES;
            const size_t exc_len = load_u16(exc_hdr);
            if (exc_len == 0) return 0;
            const uint8_t* exc = exc_hdr + 2;
            if (s == 0) {
                uint32_t k_pre = plane_count_slice(mode, planes, 0, e, esc_code);
                return count_bytes(exc, k_pre, c);
            }
            if (e == B_SIZE) {
                uint32_t k_suf = plane_count_slice(mode, planes, s, B_SIZE, esc_code);
                return count_bytes(exc + (exc_len - k_suf), k_suf, c);
            }
            uint32_t k_pre = plane_count_slice(mode, planes, 0, s, esc_code);
            uint32_t k_mid = plane_count_slice(mode, planes, s, e, esc_code);
            return count_bytes(exc + k_pre, k_mid, c);
        }
        // MODE_SOARLE (SoA-RLE: uint16_t R, uint16_t run_end[R], uint8_t run_val[R])
        const uint16_t R = load_u16(p);
        const uint8_t* ends = p + 2;
        const uint8_t* vals = ends + static_cast<size_t>(R) * 2;
        if (R <= 32) {
            uint32_t total = 0;
#if defined(CGD_NO_AVX2)
            const __m128i tgt = _mm_set1_epi8(static_cast<char>(c));
            for (size_t base = 0; base < R; base += 16) {
                __m128i v = _mm_loadu_si128(reinterpret_cast<const __m128i*>(vals + base));
                uint32_t mask = static_cast<uint32_t>(_mm_movemask_epi8(_mm_cmpeq_epi8(v, tgt)));
                if (base + 16 > R) mask &= (1U << (R - base)) - 1U;
                while (mask) {
                    uint32_t r = static_cast<uint32_t>(base + __builtin_ctz(mask));
                    uint32_t r_start = (r == 0) ? 0U : static_cast<uint32_t>(load_u16(ends + (r - 1) * 2));
                    uint32_t r_end = static_cast<uint32_t>(load_u16(ends + r * 2));
                    uint32_t ov_s = std::max<uint32_t>(r_start, static_cast<uint32_t>(s));
                    uint32_t ov_e = std::min<uint32_t>(r_end, static_cast<uint32_t>(e));
                    if (ov_s < ov_e) total += (ov_e - ov_s);
                    mask &= mask - 1;
                }
            }
#else
            const __m256i tgt = _mm256_set1_epi8(static_cast<char>(c));
            __m256i v = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(vals));
            uint32_t mask = static_cast<uint32_t>(_mm256_movemask_epi8(_mm256_cmpeq_epi8(v, tgt)));
            if (R < 32) mask &= (1U << R) - 1U;
            while (mask) {
                uint32_t r = static_cast<uint32_t>(__builtin_ctz(mask));
                uint32_t r_start = (r == 0) ? 0U : static_cast<uint32_t>(load_u16(ends + (r - 1) * 2));
                uint32_t r_end = static_cast<uint32_t>(load_u16(ends + r * 2));
                uint32_t ov_s = std::max<uint32_t>(r_start, static_cast<uint32_t>(s));
                uint32_t ov_e = std::min<uint32_t>(r_end, static_cast<uint32_t>(e));
                if (ov_s < ov_e) total += (ov_e - ov_s);
                mask &= mask - 1;
            }
#endif
            return total;
        }
        const uint16_t r_s = (s == 0) ? 0 : soarle_find_run(ends, R, static_cast<uint16_t>(s));
        const uint16_t r_e = (e == B_SIZE) ? static_cast<uint16_t>(R - 1)
                                           : soarle_find_run(ends, R, static_cast<uint16_t>(e - 1));
        if (r_s == r_e) {
            return (vals[r_s] == c) ? static_cast<uint32_t>(e - s) : 0U;
        }
        uint32_t total = 0;
        if (vals[r_s] == c) total += load_u16(ends + static_cast<size_t>(r_s) * 2) - static_cast<uint32_t>(s);
        if (vals[r_e] == c) total += static_cast<uint32_t>(e) - load_u16(ends + static_cast<size_t>(r_e - 1) * 2);
#if defined(CGD_NO_AVX2)
        const __m128i tgt = _mm_set1_epi8(static_cast<char>(c));
        size_t cur = static_cast<size_t>(r_s) + 1;
        const size_t end_r = r_e;
        while (cur < end_r) {
            size_t chunk_len = std::min<size_t>(16, end_r - cur);
            __m128i v = _mm_loadu_si128(reinterpret_cast<const __m128i*>(vals + cur));
            uint32_t mask = static_cast<uint32_t>(_mm_movemask_epi8(_mm_cmpeq_epi8(v, tgt)));
            if (chunk_len < 16) mask &= ((1U << chunk_len) - 1U);
            while (mask) {
                uint32_t bit = static_cast<uint32_t>(__builtin_ctz(mask));
                size_t r = cur + bit;
                total += load_u16(ends + r * 2) - load_u16(ends + (r - 1) * 2);
                mask &= mask - 1;
            }
            cur += chunk_len;
        }
#else
        const __m256i tgt = _mm256_set1_epi8(static_cast<char>(c));
        size_t cur = static_cast<size_t>(r_s) + 1;
        const size_t end_r = r_e;
        while (cur < end_r) {
            size_t chunk_len = std::min<size_t>(32, end_r - cur);
            __m256i v = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(vals + cur));
            uint32_t mask = static_cast<uint32_t>(_mm256_movemask_epi8(_mm256_cmpeq_epi8(v, tgt)));
            if (chunk_len < 32) mask &= ((1U << chunk_len) - 1U);
            while (mask) {
                uint32_t bit = static_cast<uint32_t>(__builtin_ctz(mask));
                size_t r = cur + bit;
                total += load_u16(ends + r * 2) - load_u16(ends + (r - 1) * 2);
                mask &= mask - 1;
            }
            cur += chunk_len;
        }
#endif
        return total;
    }

    inline uint32_t min_ge_in_block_slice(size_t b, size_t s, size_t e, uint8_t min_target) const {
        if (s >= e) return 256;
        const uint8_t mode = block_mode(b);
        const uint8_t* p = block_begin(b);

        if (mode == MODE_CONST) {
            return (p[0] >= min_target) ? static_cast<uint32_t>(p[0]) : 256U;
        }
        if (mode == MODE_RAW) {
            return raw_min_ge(p + s, e - s, min_target);
        }
        if (mode <= MODE_TOP7) {
            const uint8_t num_pal = static_cast<uint8_t>((1U << mode) - 1U);
            const uint8_t esc_code = num_pal;
            const uint8_t* planes = p + num_pal;
            uint32_t best = 256;
            for (uint8_t k = 0; k < num_pal; ++k) {
                uint8_t sym = p[k];
                if (sym >= min_target && sym < best) {
                    if (plane_any_in_slice(mode, planes, s, e, k)) {
                        best = sym;
                        if (best == min_target) return min_target;
                    }
                }
            }
            const uint8_t* exc_hdr = planes + static_cast<size_t>(mode) * PLANE_BYTES;
            if (load_u16(exc_hdr) > 0) {
                uint32_t k_mid = plane_count_slice(mode, planes, s, e, esc_code);
                if (k_mid > 0) {
                    uint32_t k_pre = plane_count_slice(mode, planes, 0, s, esc_code);
                    uint32_t exc_min = raw_min_ge(exc_hdr + 2 + k_pre, k_mid, min_target);
                    if (exc_min < best) best = exc_min;
                }
            }
            return best;
        }
        // MODE_SOARLE (SoA-RLE)
        const uint16_t R = load_u16(p);
        const uint8_t* ends = p + 2;
        const uint8_t* vals = ends + static_cast<size_t>(R) * 2;
        const uint16_t r_s = (s == 0) ? 0 : soarle_find_run(ends, R, static_cast<uint16_t>(s));
        const uint16_t r_e = (e == B_SIZE) ? static_cast<uint16_t>(R - 1)
                                           : soarle_find_run(ends, R, static_cast<uint16_t>(e - 1));
        return raw_min_ge(vals + r_s, static_cast<size_t>(r_e - r_s + 1), min_target);
    }

    static CGD_ALWAYS_INLINE void pack_seen_mask_or(const uint8_t seen[256], uint64_t present[4]) {
#if defined(CGD_NO_AVX2)
        sse_pack_seen_mask_or(seen, present);
#else
        const __m256i zero = _mm256_setzero_si256();
        for (int w = 0; w < 4; ++w) {
            __m256i v0 = _mm256_load_si256(reinterpret_cast<const __m256i*>(seen + w * 64));
            __m256i v1 = _mm256_load_si256(reinterpret_cast<const __m256i*>(seen + w * 64 + 32));
            uint32_t m0 = ~static_cast<uint32_t>(_mm256_movemask_epi8(_mm256_cmpeq_epi8(v0, zero)));
            uint32_t m1 = ~static_cast<uint32_t>(_mm256_movemask_epi8(_mm256_cmpeq_epi8(v1, zero)));
            present[w] |= static_cast<uint64_t>(m0) | (static_cast<uint64_t>(m1) << 32);
        }
#endif
    }

    inline void mark_present_in_block_slice(size_t b, size_t s, size_t e, uint64_t present[4]) const {
        if (s >= e) return;
        const uint8_t mode = block_mode(b);
        const uint8_t* p = block_begin(b);

        auto set_bit = [&](uint8_t sym) {
            present[sym >> 6] |= (1ULL << (sym & 63));
        };

        if (mode == MODE_CONST) {
            set_bit(p[0]);
            return;
        }
        if (mode == MODE_RAW) {
            if (e - s < 32) {
                for (size_t i = s; i < e; ++i) set_bit(p[i]);
                return;
            }
            alignas(32) uint8_t seen[256] = {};
            size_t i = s;
            for (; i + 4 <= e; i += 4) {
                seen[p[i]] = 1;
                seen[p[i + 1]] = 1;
                seen[p[i + 2]] = 1;
                seen[p[i + 3]] = 1;
            }
            for (; i < e; ++i) seen[p[i]] = 1;
            pack_seen_mask_or(seen, present);
            return;
        }
        if (mode <= MODE_TOP7) {
            const uint8_t num_pal = static_cast<uint8_t>((1U << mode) - 1U);
            const uint8_t esc_code = num_pal;
            const uint8_t* planes = p + num_pal;
            for (uint8_t k = 0; k < num_pal; ++k) {
                if (plane_any_in_slice(mode, planes, s, e, k)) set_bit(p[k]);
            }
            const uint8_t* exc_hdr = planes + static_cast<size_t>(mode) * PLANE_BYTES;
            if (load_u16(exc_hdr) > 0) {
                uint32_t k_mid = plane_count_slice(mode, planes, s, e, esc_code);
                if (k_mid > 0) {
                    uint32_t k_pre = plane_count_slice(mode, planes, 0, s, esc_code);
                    const uint8_t* exc = exc_hdr + 2 + k_pre;
                    for (uint32_t i = 0; i < k_mid; ++i) set_bit(exc[i]);
                }
            }
            return;
        }
        // MODE_SOARLE (SoA-RLE)
        const uint16_t R = load_u16(p);
        const uint8_t* ends = p + 2;
        const uint8_t* vals = ends + static_cast<size_t>(R) * 2;
        const uint16_t r_s = (s == 0) ? 0 : soarle_find_run(ends, R, static_cast<uint16_t>(s));
        const uint16_t r_e = (e == B_SIZE) ? static_cast<uint16_t>(R - 1)
                                           : soarle_find_run(ends, R, static_cast<uint16_t>(e - 1));
        const size_t cnt = static_cast<size_t>(r_e - r_s + 1);
        if (cnt < 32) {
            for (size_t r = r_s; r <= r_e; ++r) set_bit(vals[r]);
            return;
        }
        alignas(32) uint8_t seen[256] = {};
        size_t r = r_s;
        for (; r + 4 <= static_cast<size_t>(r_e) + 1; r += 4) {
            seen[vals[r]] = 1;
            seen[vals[r + 1]] = 1;
            seen[vals[r + 2]] = 1;
            seen[vals[r + 3]] = 1;
        }
        for (; r <= r_e; ++r) seen[vals[r]] = 1;
        pack_seen_mask_or(seen, present);
    }

    template <typename CountT>
    inline void accumulate_block_hist(size_t b, size_t s, size_t e, CountT* hist) const {
        if (s >= e) return;
        const uint8_t mode = block_mode(b);
        const uint8_t* p = block_begin(b);

        if (mode == MODE_CONST) {
            hist[p[0]] += static_cast<CountT>(e - s);
            return;
        }
        if (mode == MODE_RAW) {
            for (size_t i = s; i < e; ++i) hist[p[i]]++;
            return;
        }
        if (mode == MODE_TOP1) {
            const uint8_t* planes = p + 1;
            const uint32_t c0 = plane_count_slice_t<MODE_TOP1>(planes, s, e, 0);
            const uint32_t c_esc = static_cast<uint32_t>(e - s) - c0;
            hist[p[0]] += static_cast<CountT>(c0);
            if (c_esc > 0) {
                const uint8_t* exc_hdr = planes + PLANE_BYTES;
                const uint32_t k_pre = plane_count_slice_t<MODE_TOP1>(planes, 0, s, 1);
                const uint8_t* exc = exc_hdr + 2 + k_pre;
                for (uint32_t i = 0; i < c_esc; ++i) hist[exc[i]]++;
            }
            return;
        }
        if (mode <= MODE_TOP7) {
            const uint8_t num_pal = static_cast<uint8_t>((1U << mode) - 1U);
            const uint8_t esc_code = num_pal;
            const uint8_t* planes = p + num_pal;
            for (uint8_t k = 0; k < num_pal; ++k) {
                hist[p[k]] += static_cast<CountT>(plane_count_slice(mode, planes, s, e, k));
            }
            const uint8_t* exc_hdr = planes + static_cast<size_t>(mode) * PLANE_BYTES;
            if (load_u16(exc_hdr) > 0) {
                uint32_t k_mid = plane_count_slice(mode, planes, s, e, esc_code);
                if (k_mid > 0) {
                    uint32_t k_pre = plane_count_slice(mode, planes, 0, s, esc_code);
                    const uint8_t* exc = exc_hdr + 2 + k_pre;
                    for (uint32_t i = 0; i < k_mid; ++i) hist[exc[i]]++;
                }
            }
            return;
        }
        // MODE_SOARLE (SoA-RLE)
        const uint16_t R = load_u16(p);
        const uint8_t* ends = p + 2;
        const uint8_t* vals = ends + static_cast<size_t>(R) * 2;
        const uint16_t r_s = (s == 0) ? 0 : soarle_find_run(ends, R, static_cast<uint16_t>(s));
        const uint16_t r_e = (e == B_SIZE) ? static_cast<uint16_t>(R - 1)
                                           : soarle_find_run(ends, R, static_cast<uint16_t>(e - 1));
        if (r_s == r_e) {
            hist[vals[r_s]] += static_cast<CountT>(e - s);
            return;
        }
        uint16_t prev = load_u16(ends + static_cast<size_t>(r_s) * 2);
        hist[vals[r_s]] += static_cast<CountT>(prev - s);
        for (size_t r = static_cast<size_t>(r_s) + 1; r < r_e; ++r) {
            uint16_t cur = load_u16(ends + r * 2);
            hist[vals[r]] += static_cast<CountT>(cur - prev);
            prev = cur;
        }
        hist[vals[r_e]] += static_cast<CountT>(e - prev);
    }

    template <class T>
    static size_t write_pod_vec(const std::vector<T>& vec, std::ostream& out) {
        size_t sz = vec.size();
        out.write(reinterpret_cast<const char*>(&sz), sizeof(sz));
        size_t written = sizeof(sz);
        if (sz > 0) {
            out.write(reinterpret_cast<const char*>(vec.data()), sz * sizeof(T));
            written += sz * sizeof(T);
        }
        return written;
    }

    template <class T>
    static void read_pod_vec(std::vector<T>& vec, std::istream& in) {
        size_t sz = 0;
        in.read(reinterpret_cast<char*>(&sz), sizeof(sz));
        vec.resize(sz);
        if (sz > 0) {
            in.read(reinterpret_cast<char*>(vec.data()), sz * sizeof(T));
        }
    }

public:
    static constexpr int default_multi_threshold = 6;
    size_t n = 0;
    uint16_t sigma = 256;
    std::vector<uint32_t> superblocks;
    std::vector<uint16_t> blocks;
    std::vector<uint64_t> sb_payload_off;
    std::vector<uint16_t> blk_rel_meta;
    std::vector<uint8_t> payload;

    void build(const std::vector<uint8_t>& input, uint32_t hrle_threshold_pct = 70) {
        n = input.size();
        if (n == 0) {
            sigma = 16;
            superblocks.assign(2 * sigma, 0);
            blocks.assign(2 * sigma, 0);
            sb_payload_off.assign(1, 0);
            blk_rel_meta.assign(1, 0);
            payload.assign(64, 0);
            return;
        }

        uint8_t max_byte = 0;
        for (uint8_t v : input) {
            if (v > max_byte) max_byte = v;
        }
        sigma = static_cast<uint16_t>(std::min<size_t>(256, ((static_cast<size_t>(max_byte) + 1 + 15) / 16) * 16));

        const size_t num_sb = (n + S_SIZE - 1) / S_SIZE;
        const size_t num_b = (n + B_SIZE - 1) / B_SIZE;
        superblocks.assign((num_sb + 2) * sigma, 0);
        blocks.assign((num_b + 2) * sigma, 0);
        sb_payload_off.assign(num_sb + 1, 0);
        blk_rel_meta.assign(num_b + 1, 0);
        payload.clear();
        payload.reserve(n / 2 + 1024);

        std::vector<uint32_t> running(sigma, 0);
        std::vector<uint32_t> sb_start(sigma, 0);

        std::array<uint8_t, 256> sym_order{};
        std::array<uint8_t, 256> sym_code{};

        uint64_t cur_sb_off = 0;
        for (size_t b = 0; b < num_b; ++b) {
            const size_t b_pos = b * B_SIZE;
            const size_t b_len = std::min(B_SIZE, n - b_pos);
            const uint8_t* src = input.data() + b_pos;

            // Pad payload to 8-byte alignment before each block
            if (payload.size() & 7U) {
                payload.resize((payload.size() + 7U) & ~size_t(7), 0);
            }

            if (b_pos % S_SIZE == 0) {
                size_t sb = b_pos / S_SIZE;
                std::memcpy(&superblocks[sb * sigma], running.data(), sigma * sizeof(uint32_t));
                sb_start = running;
                cur_sb_off = payload.size();
                sb_payload_off[sb] = cur_sb_off;
            }
            uint16_t* b_out = &blocks[b * sigma];
            for (size_t c = 0; c < sigma; ++c) {
                b_out[c] = static_cast<uint16_t>(running[c] - sb_start[c]);
            }

            uint32_t freq[256] = {};
            for (size_t i = 0; i < b_len; ++i) freq[src[i]]++;
            for (size_t c = 0; c < sigma; ++c) running[c] += freq[c];

            const uint16_t rel_off = static_cast<uint16_t>(payload.size() - cur_sb_off);

            if (b_len < B_SIZE) {
                blk_rel_meta[b] = static_cast<uint16_t>(rel_off | MODE_RAW);
                payload.insert(payload.end(), src, src + b_len);
                continue;
            }

            size_t distinct = 0;
            for (size_t c = 0; c < sigma; ++c) {
                if (freq[c] > 0) sym_order[distinct++] = static_cast<uint8_t>(c);
            }

            if (distinct == 1) {
                blk_rel_meta[b] = static_cast<uint16_t>(rel_off | MODE_CONST);
                payload.push_back(sym_order[0]);
                continue;
            }

            std::sort(sym_order.begin(), sym_order.begin() + distinct, [&](uint8_t a, uint8_t b_sym) {
                if (freq[a] != freq[b_sym]) return freq[a] > freq[b_sym];
                return a < b_sym;
            });

            auto top_sum = [&](size_t k) -> size_t {
                size_t lim = std::min(k, distinct);
                size_t s = 0;
                for (size_t i = 0; i < lim; ++i) s += freq[sym_order[i]];
                return s;
            };

            const size_t sz_top1 = 1 + PLANE_BYTES + 2 + (B_SIZE - top_sum(1));
            const size_t sz_top3 = 3 + 2 * PLANE_BYTES + 2 + (B_SIZE - top_sum(3));
            const size_t sz_top7 = 7 + 3 * PLANE_BYTES + 2 + (B_SIZE - top_sum(7));
            const size_t sz_raw = B_SIZE;

            uint8_t best_mode = MODE_RAW;
            size_t best_sz = sz_raw;
            if (sz_top1 < best_sz) { best_sz = sz_top1; best_mode = MODE_TOP1; }
            if (sz_top3 < best_sz) { best_sz = sz_top3; best_mode = MODE_TOP3; }
            if (sz_top7 < best_sz) { best_sz = sz_top7; best_mode = MODE_TOP7; }

            if (hrle_threshold_pct > 0) {
                uint16_t R = 1;
                for (size_t i = 1; i < B_SIZE; ++i) R += (src[i] != src[i - 1]);
                const size_t sz_soarle = 2 + static_cast<size_t>(R) * 3;
                if (sz_soarle * 100 < best_sz * hrle_threshold_pct) {
                    blk_rel_meta[b] = static_cast<uint16_t>(rel_off | MODE_SOARLE);
                    const size_t base_off = payload.size();
                    payload.resize(base_off + sz_soarle);
                    uint8_t* dst = payload.data() + base_off;
                    store_u16(dst, R);
                    uint8_t* ends_dst = dst + 2;
                    uint8_t* vals_dst = ends_dst + static_cast<size_t>(R) * 2;
                    size_t run_idx = 0;
                    for (size_t i = 1; i < B_SIZE; ++i) {
                        if (src[i] != src[i - 1]) {
                            store_u16(ends_dst + run_idx * 2, static_cast<uint16_t>(i));
                            vals_dst[run_idx] = src[i - 1];
                            ++run_idx;
                        }
                    }
                    store_u16(ends_dst + run_idx * 2, static_cast<uint16_t>(B_SIZE));
                    vals_dst[run_idx] = src[B_SIZE - 1];
                    continue;
                }
            }

            blk_rel_meta[b] = static_cast<uint16_t>(rel_off | best_mode);
            if (best_mode == MODE_RAW) {
                payload.insert(payload.end(), src, src + B_SIZE);
            } else {
                const uint8_t num_pal = static_cast<uint8_t>((1U << best_mode) - 1U);
                const uint8_t esc_code = num_pal;
                sym_code.fill(esc_code);
                for (uint8_t k = 0; k < num_pal; ++k) {
                    if (k < distinct) {
                        uint8_t s = sym_order[k];
                        payload.push_back(s);
                        sym_code[s] = k;
                    } else {
                        payload.push_back(sym_order[0]);
                    }
                }
                const size_t planes_off = payload.size();
                payload.resize(planes_off + static_cast<size_t>(best_mode) * PLANE_BYTES + 2, 0);
                uint8_t* planes = payload.data() + planes_off;

                std::vector<uint8_t> exc;
                exc.reserve(B_SIZE - top_sum(num_pal));
                for (size_t w = 0; w < W64; ++w) {
                    uint64_t w0 = 0, w1 = 0, w2 = 0;
                    const size_t base = w * 64;
                    for (size_t bit = 0; bit < 64; ++bit) {
                        uint8_t v = src[base + bit];
                        uint8_t code = sym_code[v];
                        if (code & 1) w0 |= (1ULL << bit);
                        if (code & 2) w1 |= (1ULL << bit);
                        if (code & 4) w2 |= (1ULL << bit);
                        if (code == esc_code) exc.push_back(v);
                    }
                    if (best_mode == MODE_TOP1) {
                        store_u64(planes + w * 8, w0);
                    } else if (best_mode == MODE_TOP3) {
                        store_u64(planes + w * 16, w0);
                        store_u64(planes + w * 16 + 8, w1);
                    } else {
                        store_u64(planes + w * 24, w0);
                        store_u64(planes + w * 24 + 8, w1);
                        store_u64(planes + w * 24 + 16, w2);
                    }
                }
                store_u16(planes + static_cast<size_t>(best_mode) * PLANE_BYTES, static_cast<uint16_t>(exc.size()));
                payload.insert(payload.end(), exc.begin(), exc.end());
            }
        }

        std::memcpy(&superblocks[num_sb * sigma], running.data(), sigma * sizeof(uint32_t));
        const size_t final_sb = (num_b * B_SIZE) / S_SIZE;
        uint16_t* final_b_ptr = &blocks[num_b * sigma];
        const uint32_t* final_sb_ptr = &superblocks[final_sb * sigma];
        for (size_t c = 0; c < sigma; ++c) {
            final_b_ptr[c] = static_cast<uint16_t>(running[c] - final_sb_ptr[c]);
        }

        sb_payload_off[num_sb] = payload.size();
        payload.resize(payload.size() + 64, 0);
    }

    inline uint32_t block_count(size_t b_idx, uint8_t c) const {
        if (__builtin_expect(c >= sigma, 0)) return 0;
        return superblocks[((b_idx * B_SIZE) / S_SIZE) * sigma + c] + blocks[b_idx * sigma + c];
    }

    inline uint8_t access(size_t idx) const {
        const size_t b = idx / B_SIZE;
        const size_t off = idx - b * B_SIZE;
        const uint8_t mode = block_mode(b);
        const uint8_t* p = block_begin(b);

        if (mode == MODE_CONST) return p[0];
        if (mode == MODE_RAW) return p[off];
        if (mode <= MODE_TOP7) {
            const uint8_t num_pal = static_cast<uint8_t>((1U << mode) - 1U);
            const uint8_t esc_code = num_pal;
            const uint8_t* planes = p + num_pal;
            const size_t w = off >> 6;
            const uint8_t bit = static_cast<uint8_t>(off & 63);
            uint8_t code = 0;
            if (mode == MODE_TOP1) {
                code = static_cast<uint8_t>((load_u64(planes + w * 8) >> bit) & 1ULL);
            } else if (mode == MODE_TOP3) {
                const uint8_t* wp = planes + w * 16;
                code = static_cast<uint8_t>(((load_u64(wp) >> bit) & 1ULL) |
                                            (((load_u64(wp + 8) >> bit) & 1ULL) << 1));
            } else {
                const uint8_t* wp = planes + w * 24;
                code = static_cast<uint8_t>(((load_u64(wp) >> bit) & 1ULL) |
                                            (((load_u64(wp + 8) >> bit) & 1ULL) << 1) |
                                            (((load_u64(wp + 16) >> bit) & 1ULL) << 2));
            }
            if (code < esc_code) return p[code];
            const uint8_t* exc = planes + static_cast<size_t>(mode) * PLANE_BYTES + 2;
            uint32_t k = plane_count_slice(mode, planes, 0, off, esc_code);
            return exc[k];
        }
        // MODE_SOARLE (SoA-RLE)
        const uint16_t R = load_u16(p);
        const uint8_t* ends = p + 2;
        const uint8_t* vals = ends + static_cast<size_t>(R) * 2;
        return vals[soarle_find_run(ends, R, static_cast<uint16_t>(off))];
    }

    inline uint32_t rank(uint8_t c, size_t idx) const {
        if (__builtin_expect(idx == 0 || n == 0 || c >= sigma, 0)) return 0;
        if (__builtin_expect(idx > n, 0)) idx = n;

        const size_t b_idx = idx / B_SIZE;
        const size_t offset = idx - b_idx * B_SIZE;

        const size_t sb_idx = idx / S_SIZE;
        const uint16_t meta = blk_rel_meta[b_idx];
        const uint8_t* blk_ptr_p = payload.data() + sb_payload_off[sb_idx] + (meta & 0xFFF8U);
        __builtin_prefetch(blk_ptr_p, 0, 0);
        const uint32_t sb_val = superblocks[sb_idx * sigma + c];
        const uint32_t base = sb_val + blocks[b_idx * sigma + c];
        if (offset == 0) return base;

        if ((b_idx + 1) * B_SIZE <= n) {
            const size_t next_b = b_idx + 1;
            const uint32_t next_sb = ((next_b * B_SIZE) % S_SIZE == 0)
                                         ? superblocks[(sb_idx + 1) * sigma + c]
                                         : sb_val;
            const uint32_t next = next_sb + blocks[next_b * sigma + c];
            if (base == next) return base;
            if (next - base == B_SIZE) return base + static_cast<uint32_t>(offset);
            if (offset > B_SIZE / 2) {
                return next - count_in_block_slice(b_idx, offset, B_SIZE, c);
            }
        }
        return base + count_in_block_slice(b_idx, 0, offset, c);
    }

    inline uint32_t rank_prefetch_next(
        uint8_t c, size_t idx,
        const CompressedByteRank* next_idx, uint8_t next_c, uint64_t cur_C) const {
        if (__builtin_expect(idx == 0 || c >= sigma, 0)) return 0;
        if (__builtin_expect(idx > n, 0)) idx = n;

        const size_t b_idx = idx / B_SIZE;
        const size_t offset = idx - b_idx * B_SIZE;
        const size_t sb_idx = idx / S_SIZE;

        const uint16_t meta = blk_rel_meta[b_idx];
        const uint8_t* blk_ptr_p = payload.data() + sb_payload_off[sb_idx] + (meta & 0xFFF8U);
        __builtin_prefetch(blk_ptr_p, 0, 0);

        const uint32_t sb_val = superblocks[sb_idx * sigma + c];
        const uint32_t base = sb_val + blocks[b_idx * sigma + c];

        if (next_idx) {
            const uint64_t est = cur_C + base;
            if (est <= next_idx->n && next_c < next_idx->sigma) {
                const size_t nb = est / B_SIZE;
                const size_t nsb = est / S_SIZE;
                __builtin_prefetch(&next_idx->superblocks[nsb * next_idx->sigma + next_c], 0, 1);
                __builtin_prefetch(&next_idx->blocks[nb * next_idx->sigma + next_c], 0, 1);
                if ((nb + 1) * B_SIZE <= next_idx->n) {
                    __builtin_prefetch(&next_idx->blocks[(nb + 1) * next_idx->sigma + next_c], 0, 1);
                }
                __builtin_prefetch(&next_idx->blk_rel_meta[nb], 0, 1);
                __builtin_prefetch(&next_idx->sb_payload_off[nsb], 0, 1);
            }
        }

        if (offset == 0) return base;

        if ((b_idx + 1) * B_SIZE <= n) {
            const size_t next_b = b_idx + 1;
            const uint32_t next_sb = ((next_b * B_SIZE) % S_SIZE == 0)
                                         ? superblocks[(sb_idx + 1) * sigma + c]
                                         : sb_val;
            const uint32_t next = next_sb + blocks[next_b * sigma + c];
            if (base == next) return base;
            if (next - base == B_SIZE) return base + static_cast<uint32_t>(offset);
            if (offset > B_SIZE / 2) {
                return next - count_in_block_slice(b_idx, offset, B_SIZE, c);
            }
        }
        return base + count_in_block_slice(b_idx, 0, offset, c);
    }

    inline uint32_t rank_prefetch_data(
        uint8_t c, size_t idx, const CompressedByteRank* next_idx, uint64_t cur_C) const {
        if (__builtin_expect(idx == 0 || c >= sigma, 0)) return 0;
        if (__builtin_expect(idx > n, 0)) idx = n;

        const size_t b_idx = idx / B_SIZE;
        const size_t offset = idx - b_idx * B_SIZE;
        const size_t sb_idx = idx / S_SIZE;

        const uint16_t meta = blk_rel_meta[b_idx];
        const uint8_t* blk_ptr_p = payload.data() + sb_payload_off[sb_idx] + (meta & 0xFFF8U);
        __builtin_prefetch(blk_ptr_p, 0, 0);

        const uint32_t sb_val = superblocks[sb_idx * sigma + c];
        const uint32_t base = sb_val + blocks[b_idx * sigma + c];

        if (next_idx) {
            const uint64_t est = cur_C + base;
            if (est <= next_idx->n) {
                __builtin_prefetch(&next_idx->blk_rel_meta[est / B_SIZE], 0, 1);
                __builtin_prefetch(&next_idx->sb_payload_off[est / S_SIZE], 0, 1);
            }
        }

        if (offset == 0) return base;

        if ((b_idx + 1) * B_SIZE <= n) {
            const size_t next_b = b_idx + 1;
            const uint32_t next_sb = ((next_b * B_SIZE) % S_SIZE == 0)
                                         ? superblocks[(sb_idx + 1) * sigma + c]
                                         : sb_val;
            const uint32_t next = next_sb + blocks[next_b * sigma + c];
            if (base == next) return base;
            if (next - base == B_SIZE) return base + static_cast<uint32_t>(offset);
            if (offset > B_SIZE / 2) {
                return next - count_in_block_slice(b_idx, offset, B_SIZE, c);
            }
        }
        return base + count_in_block_slice(b_idx, 0, offset, c);
    }

    inline uint32_t count_in_slice(size_t l, size_t r, uint8_t c) const {
        if (__builtin_expect(l > r || n == 0 || c >= sigma, 0)) return 0;
        if (r >= n) r = n - 1;
        if (l > r) return 0;

        const size_t b_l = l / B_SIZE;
        const size_t b_r = r / B_SIZE;
        if (b_l == b_r) {
            if ((b_l + 1) * B_SIZE <= n) {
                uint32_t diff = block_count(b_l + 1, c) - block_count(b_l, c);
                if (diff == 0) return 0;
                if (diff == B_SIZE) return static_cast<uint32_t>(r - l + 1);
            }
            return count_in_block_slice(b_l, l - b_l * B_SIZE, r - b_l * B_SIZE + 1, c);
        }

        uint32_t total = count_in_block_slice(b_l, l - b_l * B_SIZE, B_SIZE, c);
        if (b_r > b_l + 1) {
            total += block_count(b_r, c) - block_count(b_l + 1, c);
        }
        total += count_in_block_slice(b_r, 0, r - b_r * B_SIZE + 1, c);
        return total;
    }

    inline std::pair<size_t, size_t> rank_pair(uint8_t c, size_t l, size_t r_plus_1) const {
        if (__builtin_expect(n == 0 || c >= sigma, 0)) return {0, 0};
        size_t rl = rank(c, l);
        if (__builtin_expect(l >= r_plus_1, 0)) return {rl, rl};
        if (r_plus_1 > n) r_plus_1 = n;
        if (l >= r_plus_1) return {rl, rl};
        if (l / B_SIZE == (r_plus_1 - 1) / B_SIZE || (r_plus_1 - l) <= 128) {
            return {rl, rl + count_in_slice(l, r_plus_1 - 1, c)};
        }
        return {rl, rank(c, r_plus_1)};
    }

    inline std::pair<size_t, size_t> rank_pair_prefetch_next(
        uint8_t c, size_t l, size_t r_plus_1,
        const CompressedByteRank* next_idx, uint8_t next_c, uint64_t cur_C) const {
        if (__builtin_expect(n == 0 || c >= sigma, 0)) return {0, 0};
        size_t rl = rank_prefetch_next(c, l, next_idx, next_c, cur_C);
        if (__builtin_expect(l >= r_plus_1, 0)) return {rl, rl};
        if (r_plus_1 > n) r_plus_1 = n;
        if (l >= r_plus_1) return {rl, rl};
        if (l / B_SIZE == (r_plus_1 - 1) / B_SIZE || (r_plus_1 - l) <= 128) {
            return {rl, rl + count_in_slice(l, r_plus_1 - 1, c)};
        }
        return {rl, rank_prefetch_next(c, r_plus_1, next_idx, next_c, cur_C)};
    }

    inline std::pair<size_t, size_t> rank_pair_prefetch_data(
        uint8_t c, size_t l, size_t r_plus_1,
        const CompressedByteRank* next_idx, uint64_t cur_C) const {
        if (__builtin_expect(n == 0 || c >= sigma, 0)) return {0, 0};
        size_t rl = rank_prefetch_data(c, l, next_idx, cur_C);
        if (__builtin_expect(l >= r_plus_1, 0)) return {rl, rl};
        if (r_plus_1 > n) r_plus_1 = n;
        if (l >= r_plus_1) return {rl, rl};
        if (l / B_SIZE == (r_plus_1 - 1) / B_SIZE || (r_plus_1 - l) <= 128) {
            return {rl, rl + count_in_slice(l, r_plus_1 - 1, c)};
        }
        return {rl, rank(c, r_plus_1)};
    }

    inline size_t select(uint8_t c, size_t k) const {
        if (__builtin_expect(n == 0, 0)) return 0;
        if (__builtin_expect(c >= sigma, 0)) return n;
        const size_t num_sb = (n + S_SIZE - 1) / S_SIZE;
        if (__builtin_expect(k >= superblocks[num_sb * sigma + c], 0)) return n;

        size_t low_sb = 0, high_sb = num_sb - 1, sb = 0;
        while (low_sb <= high_sb) {
            size_t mid = low_sb + (high_sb - low_sb) / 2;
            if (superblocks[mid * sigma + c] <= k) {
                sb = mid;
                low_sb = mid + 1;
            } else {
                if (mid == 0) break;
                high_sb = mid - 1;
            }
        }

        const size_t start_b = sb * (S_SIZE / B_SIZE);
        const size_t num_b = (n + B_SIZE - 1) / B_SIZE;
        const size_t end_b = std::min((sb + 1) * (S_SIZE / B_SIZE), num_b);
        const uint32_t sb_base = superblocks[sb * sigma + c];

        size_t low_b = start_b, high_b = end_b - 1, b = start_b;
        while (low_b <= high_b) {
            size_t mid = low_b + (high_b - low_b) / 2;
            if (sb_base + blocks[mid * sigma + c] <= k) {
                b = mid;
                low_b = mid + 1;
            } else {
                if (mid == 0) break;
                high_b = mid - 1;
            }
        }

        uint32_t rem = static_cast<uint32_t>(k - (sb_base + blocks[b * sigma + c]));
        const size_t base_pos = b * B_SIZE;
        const size_t b_len = std::min(B_SIZE, n - base_pos);
        const uint8_t mode = block_mode(b);
        const uint8_t* p = block_begin(b);

        if (mode == MODE_CONST) {
            return (p[0] == c && rem < b_len) ? (base_pos + rem) : n;
        }
        if (mode == MODE_RAW) {
            size_t off = select_bytes(p, b_len, c, rem);
            return (off < b_len) ? (base_pos + off) : n;
        }
        if (mode <= MODE_TOP7) {
            const uint8_t num_pal = static_cast<uint8_t>((1U << mode) - 1U);
            const uint8_t esc_code = num_pal;
            const uint8_t* planes = p + num_pal;
            for (uint8_t code = 0; code < num_pal; ++code) {
                if (p[code] == c) {
                    size_t off = plane_select(mode, planes, code, rem);
                    return (off < B_SIZE) ? (base_pos + off) : n;
                }
            }
            const uint8_t* exc_hdr = planes + static_cast<size_t>(mode) * PLANE_BYTES;
            const size_t exc_len = load_u16(exc_hdr);
            size_t exc_idx = select_bytes(exc_hdr + 2, exc_len, c, rem);
            if (exc_idx >= exc_len) return n;
            size_t off = plane_select(mode, planes, esc_code, static_cast<uint32_t>(exc_idx));
            return (off < B_SIZE) ? (base_pos + off) : n;
        }
        // MODE_SOARLE (SoA-RLE)
        const uint16_t R = load_u16(p);
        const uint8_t* ends = p + 2;
        const uint8_t* vals = ends + static_cast<size_t>(R) * 2;
#if defined(CGD_NO_AVX2)
        const __m128i tgt = _mm_set1_epi8(static_cast<char>(c));
        size_t cur = 0;
        while (cur < R) {
            size_t chunk_len = std::min<size_t>(16, R - cur);
            __m128i v = _mm_loadu_si128(reinterpret_cast<const __m128i*>(vals + cur));
            uint32_t mask = static_cast<uint32_t>(_mm_movemask_epi8(_mm_cmpeq_epi8(v, tgt)));
            if (chunk_len < 16) mask &= ((1U << chunk_len) - 1U);
            while (mask) {
                uint32_t bit = static_cast<uint32_t>(__builtin_ctz(mask));
                size_t r = cur + bit;
                uint16_t start = (r == 0) ? 0 : load_u16(ends + (r - 1) * 2);
                uint16_t len = static_cast<uint16_t>(load_u16(ends + r * 2) - start);
                if (rem < len) return base_pos + start + rem;
                rem -= len;
                mask &= mask - 1;
            }
            cur += chunk_len;
        }
#else
        const __m256i tgt = _mm256_set1_epi8(static_cast<char>(c));
        size_t cur = 0;
        while (cur < R) {
            size_t chunk_len = std::min<size_t>(32, R - cur);
            __m256i v = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(vals + cur));
            uint32_t mask = static_cast<uint32_t>(_mm256_movemask_epi8(_mm256_cmpeq_epi8(v, tgt)));
            if (chunk_len < 32) mask &= ((1U << chunk_len) - 1U);
            while (mask) {
                uint32_t bit = static_cast<uint32_t>(__builtin_ctz(mask));
                size_t r = cur + bit;
                uint16_t start = (r == 0) ? 0 : load_u16(ends + (r - 1) * 2);
                uint16_t len = static_cast<uint16_t>(load_u16(ends + r * 2) - start);
                if (rem < len) return base_pos + start + rem;
                rem -= len;
                mask &= mask - 1;
            }
            cur += chunk_len;
        }
#endif
        return n;
    }

    inline uint32_t simd_scan_min_ge(size_t l, size_t r, uint8_t min_target) const {
        if (__builtin_expect(l > r || n == 0 || min_target >= sigma, 0)) return 256;
        if (r >= n) r = n - 1;
        if (l > r) return 256;

        const size_t b_l = l / B_SIZE;
        const size_t b_r = r / B_SIZE;
        if (b_l == b_r) {
            return min_ge_in_block_slice(b_l, l - b_l * B_SIZE, r - b_l * B_SIZE + 1, min_target);
        }

        uint32_t best = min_ge_in_block_slice(b_l, l - b_l * B_SIZE, B_SIZE, min_target);
        if (best == min_target) return min_target;

        if (b_r > b_l + 1) {
            uint32_t mid_best = find_first_block_cand(b_l + 1, b_r, min_target, best);
            if (mid_best < best) {
                best = mid_best;
                if (best == min_target) return min_target;
            }
        }

        uint32_t right_best = min_ge_in_block_slice(b_r, 0, r - b_r * B_SIZE + 1, min_target);
        return std::min(best, right_best);
    }

    inline uint32_t find_first_block_cand(size_t b_start, size_t b_end,
                                          uint32_t cand_start, uint32_t cand_limit) const {
        const uint32_t eff_limit = std::min<uint32_t>(cand_limit, sigma);
        if (cand_start >= eff_limit) return cand_limit;

        const size_t sb_s_idx = (b_start * B_SIZE) / S_SIZE;
        const size_t sb_e_idx = (b_end * B_SIZE) / S_SIZE;
        const uint16_t* b_s = blk_ptr(b_start);
        const uint16_t* b_e = blk_ptr(b_end);

        uint32_t cand = cand_start;
#if defined(CGD_NO_AVX2)
        if (sb_s_idx == sb_e_idx) {
            for (; cand + 8 <= eff_limit; cand += 8) {
                uint32_t m8 = sse_diff_mask16x8(b_s, b_e, cand);
                if (m8 != 0) return cand + static_cast<uint32_t>(__builtin_ctz(m8));
            }
            for (; cand < eff_limit; ++cand) {
                if (b_e[cand] > b_s[cand]) return cand;
            }
            return cand_limit;
        }
        {
            const uint32_t* sb_s = sb_ptr(sb_s_idx);
            const uint32_t* sb_e = sb_ptr(sb_e_idx);
            for (; cand + 4 <= eff_limit; cand += 4) {
                uint32_t m4 = sse_diff_mask32x4(sb_s, b_s, sb_e, b_e, cand);
                if (m4 != 0) return cand + static_cast<uint32_t>(__builtin_ctz(m4));
            }
            for (; cand < eff_limit; ++cand) {
                if (sb_e[cand] + b_e[cand] > sb_s[cand] + b_s[cand]) return cand;
            }
            return cand_limit;
        }
#else
        if (sb_s_idx == sb_e_idx) {
            for (; cand + 16 <= eff_limit; cand += 16) {
                __m256i vs = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(b_s + cand));
                __m256i ve = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(b_e + cand));
                uint32_t m32 = ~static_cast<uint32_t>(_mm256_movemask_epi8(_mm256_cmpeq_epi16(vs, ve)));
                uint32_t m16 = _pext_u32(m32, 0x55555555U);
                if (m16 != 0) return cand + static_cast<uint32_t>(__builtin_ctz(m16));
            }
            for (; cand < eff_limit; ++cand) {
                if (b_e[cand] > b_s[cand]) return cand;
            }
            return cand_limit;
        }

        const uint32_t* sb_s = sb_ptr(sb_s_idx);
        const uint32_t* sb_e = sb_ptr(sb_e_idx);
        for (; cand + 8 <= eff_limit; cand += 8) {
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
        for (; cand < eff_limit; ++cand) {
            if (sb_e[cand] + b_e[cand] > sb_s[cand] + b_s[cand]) return cand;
        }
        return cand_limit;
#endif
    }

    inline void collect_present_bytes(size_t l, size_t r, uint64_t present[4]) const {
        present[0] = present[1] = present[2] = present[3] = 0;
        if (__builtin_expect(l > r || n == 0, 0)) return;
        if (r >= n) r = n - 1;
        if (l > r) return;

        const size_t b_l = l / B_SIZE;
        const size_t b_r = r / B_SIZE;
        if (b_l == b_r) {
            mark_present_in_block_slice(b_l, l - b_l * B_SIZE, r - b_l * B_SIZE + 1, present);
            return;
        }

        const size_t b_start = (l + B_SIZE - 1) / B_SIZE;
        const size_t b_end = (r + 1) / B_SIZE;
        if (l < b_start * B_SIZE) {
            mark_present_in_block_slice(b_l, l - b_l * B_SIZE, B_SIZE, present);
        }
        if (b_end * B_SIZE <= r) {
            mark_present_in_block_slice(b_r, 0, r - b_r * B_SIZE + 1, present);
        }

        if (b_end > b_start) {
            const size_t sb_start = (b_start * B_SIZE) / S_SIZE;
            const size_t sb_end = (b_end * B_SIZE) / S_SIZE;
            const uint16_t* b_s = blk_ptr(b_start);
            const uint16_t* b_e = blk_ptr(b_end);
#if defined(CGD_NO_AVX2)
            if (sb_start == sb_end) {
                for (uint32_t c = 0; c < sigma; c += 8) {
                    uint64_t m8 = static_cast<uint64_t>(sse_diff_mask16x8(b_s, b_e, c));
                    present[c >> 6] |= (m8 << (c & 63));
                }
            } else {
                const uint32_t* sb_s = sb_ptr(sb_start);
                const uint32_t* sb_e = sb_ptr(sb_end);
                for (uint32_t c = 0; c < sigma; c += 4) {
                    uint64_t m4 = static_cast<uint64_t>(sse_diff_mask32x4(sb_s, b_s, sb_e, b_e, c));
                    present[c >> 6] |= (m4 << (c & 63));
                }
            }
#else
            if (sb_start == sb_end) {
                for (uint32_t c = 0; c < sigma; c += 16) {
                    __m256i vs = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(b_s + c));
                    __m256i ve = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(b_e + c));
                    uint32_t m32 = ~static_cast<uint32_t>(_mm256_movemask_epi8(_mm256_cmpeq_epi16(vs, ve)));
                    uint64_t m16 = static_cast<uint64_t>(_pext_u32(m32, 0x55555555U));
                    present[c >> 6] |= (m16 << (c & 63));
                }
            } else {
                const uint32_t* sb_s = sb_ptr(sb_start);
                const uint32_t* sb_e = sb_ptr(sb_end);
                for (uint32_t c = 0; c < sigma; c += 8) {
                    __m256i cs = _mm256_add_epi32(
                        _mm256_loadu_si256(reinterpret_cast<const __m256i*>(sb_s + c)),
                        _mm256_cvtepu16_epi32(_mm_loadu_si128(reinterpret_cast<const __m128i*>(b_s + c))));
                    __m256i ce = _mm256_add_epi32(
                        _mm256_loadu_si256(reinterpret_cast<const __m256i*>(sb_e + c)),
                        _mm256_cvtepu16_epi32(_mm_loadu_si128(reinterpret_cast<const __m128i*>(b_e + c))));
                    __m256i eq = _mm256_cmpeq_epi32(cs, ce);
                    uint64_t m8 = (~static_cast<uint32_t>(_mm256_movemask_ps(_mm256_castsi256_ps(eq)))) & 0xFFU;
                    present[c >> 6] |= (m8 << (c & 63));
                }
            }
#endif
        }
    }

    inline void rank_all_at(size_t idx, uint32_t out_ranks[256]) const {
        if (__builtin_expect(idx == 0 || n == 0, 0)) {
            std::memset(out_ranks, 0, 256 * sizeof(uint32_t));
            return;
        }
        if (__builtin_expect(idx > n, 0)) idx = n;
        if (sigma < 256) {
            std::memset(out_ranks + sigma, 0, (256 - sigma) * sizeof(uint32_t));
        }

        const size_t b_idx = idx / B_SIZE;
        const size_t offset = idx - b_idx * B_SIZE;

        auto finish_hist = [&](size_t s, size_t e, bool subtract, const uint32_t* sb_cnt, const uint16_t* b_cnt) {
            alignas(32) uint16_t h[256] = {};
            accumulate_block_hist(b_idx, s, e, h);
#if defined(CGD_NO_AVX2)
            for (uint32_t c = 0; c < sigma; ++c) {
                uint32_t base = sb_cnt[c] + b_cnt[c];
                uint32_t tail = static_cast<uint32_t>(h[c]);
                out_ranks[c] = subtract ? base - tail : base + tail;
            }
#else
            for (uint32_t c = 0; c < sigma; c += 8) {
                __m256i base = _mm256_add_epi32(
                    _mm256_loadu_si256(reinterpret_cast<const __m256i*>(sb_cnt + c)),
                    _mm256_cvtepu16_epi32(_mm_loadu_si128(reinterpret_cast<const __m128i*>(b_cnt + c))));
                __m256i tail32 = _mm256_cvtepu16_epi32(_mm_load_si128(reinterpret_cast<const __m128i*>(h + c)));
                __m256i res = subtract ? _mm256_sub_epi32(base, tail32) : _mm256_add_epi32(base, tail32);
                _mm256_storeu_si256(reinterpret_cast<__m256i*>(out_ranks + c), res);
            }
#endif
        };

        if (offset > B_SIZE / 2 && (b_idx + 1) * B_SIZE <= n) {
            const size_t next_b = b_idx + 1;
            const size_t next_pos = next_b * B_SIZE;
            finish_hist(offset, B_SIZE, true, sb_ptr(next_pos / S_SIZE), blk_ptr(next_b));
            return;
        }
        finish_hist(0, offset, false, sb_ptr(idx / S_SIZE), blk_ptr(b_idx));
    }

    inline int range_ranks(size_t l, size_t r, uint8_t syms[256],
                           uint32_t out_rl[256], uint32_t out_rr[256]) const {
        if (__builtin_expect(l > r || n == 0, 0)) return 0;
        if (__builtin_expect(r >= n, 0)) r = n - 1;
        const size_t b_l = l / B_SIZE;
        const size_t b_r = r / B_SIZE;
        if (b_l == b_r) {
            if (block_mode(b_l) == MODE_CONST) {
                const size_t sb = (b_l * B_SIZE) / S_SIZE;
                const uint8_t b = block_begin(b_l)[0];
                const uint32_t rl = sb_ptr(sb)[b] + blk_ptr(b_l)[b] + static_cast<uint32_t>(l - b_l * B_SIZE);
                syms[0] = b;
                out_rl[0] = rl;
                out_rr[0] = rl + static_cast<uint32_t>(r - l + 1);
                return 1;
            }
            const size_t len = r - l + 1;
            if (len <= 8) {
                uint8_t tmp[8];
                for (size_t i = 0; i < len; ++i) {
                    const uint8_t v = access(l + i);
                    size_t p = i;
                    while (p > 0 && tmp[p - 1] > v) {
                        tmp[p] = tmp[p - 1];
                        --p;
                    }
                    tmp[p] = v;
                }
                int k = 0;
                for (size_t i = 0; i < len; ) {
                    const uint8_t b = tmp[i];
                    size_t j = i + 1;
                    while (j < len && tmp[j] == b) ++j;
                    const uint32_t rl = static_cast<uint32_t>(rank(b, l));
                    syms[k] = b;
                    out_rl[k] = rl;
                    out_rr[k] = rl + static_cast<uint32_t>(j - i);
                    ++k;
                    i = j;
                }
                return k;
            }
            alignas(32) uint16_t h[256] = {};
            accumulate_block_hist(b_l, l - b_l * B_SIZE, r - b_l * B_SIZE + 1, h);
            int k = 0;
            for (uint32_t b = 0; b < sigma; ++b) {
                if (h[b]) syms[k++] = static_cast<uint8_t>(b);
            }
            if (k < default_multi_threshold) {
                for (int i = 0; i < k; ++i) {
                    const uint32_t rl = static_cast<uint32_t>(rank(syms[i], l));
                    out_rl[i] = rl;
                    out_rr[i] = rl + h[syms[i]];
                }
                return k;
            }
            alignas(32) uint32_t rl_all[256];
            rank_all_at(l, rl_all);
            for (int i = 0; i < k; ++i) {
                const uint8_t b = syms[i];
                out_rl[i] = rl_all[b];
                out_rr[i] = rl_all[b] + h[b];
            }
            return k;
        }
        alignas(32) uint32_t rl_all[256], rr_all[256];
        rank_all_at(l, rl_all);
        rank_all_at(r + 1, rr_all);
        int k = 0;
        for (uint32_t b = 0; b < sigma; ++b) {
            if (rr_all[b] > rl_all[b]) {
                syms[k] = static_cast<uint8_t>(b);
                out_rl[k] = rl_all[b];
                out_rr[k] = rr_all[b];
                ++k;
            }
        }
        return k;
    }

    inline void count_histogram_in_slice(size_t left, size_t right, uint32_t counts[256]) const {
        if (__builtin_expect(left > right || n == 0, 0)) return;
        if (right >= n) right = n - 1;
        if (left > right) return;

        const size_t b_l = left / B_SIZE;
        const size_t b_r = right / B_SIZE;
        if (b_l == b_r) {
            accumulate_block_hist(b_l, left - b_l * B_SIZE, right - b_l * B_SIZE + 1, counts);
            return;
        }

        const size_t b_start = (left + B_SIZE - 1) / B_SIZE;
        const size_t b_end = (right + 1) / B_SIZE;
        if (left < b_start * B_SIZE) {
            accumulate_block_hist(b_l, left - b_l * B_SIZE, B_SIZE, counts);
        }
        if (b_end * B_SIZE <= right) {
            accumulate_block_hist(b_r, 0, right - b_r * B_SIZE + 1, counts);
        }

        if (b_end > b_start) {
            const uint32_t* sb_s = sb_ptr((b_start * B_SIZE) / S_SIZE);
            const uint32_t* sb_e = sb_ptr((b_end * B_SIZE) / S_SIZE);
            const uint16_t* b_s = blk_ptr(b_start);
            const uint16_t* b_e = blk_ptr(b_end);
            for (uint32_t c = 0; c < sigma; ++c) {
                counts[c] += (sb_e[c] + b_e[c]) - (sb_s[c] + b_s[c]);
            }
        }
    }

    inline void count_buckets_in_slice(size_t left, size_t right, size_t shift,
                                       size_t num_buckets, uint64_t* res) const {
        if (__builtin_expect(left > right || n == 0 || num_buckets == 0, 0)) return;
        uint32_t counts[256] = {};
        count_histogram_in_slice(left, right, counts);
        const size_t limit = std::min<size_t>(8, num_buckets);
        for (uint32_t c = 0; c < sigma; ++c) {
            size_t part = c >> shift;
            if (part < limit) res[part] += counts[c];
        }
    }

    inline bool exists_in_block_slice(size_t b, size_t s, size_t e, uint8_t c) const {
        if (s >= e || c >= sigma) return false;
        const uint8_t mode = block_mode(b);
        const uint8_t* p = block_begin(b);

        if (mode == MODE_CONST) {
            return p[0] == c;
        }
        if (mode == MODE_RAW) {
            return simd_exists_byte_slice(p + s, e - s, c);
        }
        if (mode <= MODE_TOP7) {
            const uint8_t num_pal = static_cast<uint8_t>((1U << mode) - 1U);
            const uint8_t esc_code = num_pal;
            const uint8_t* planes = p + num_pal;
            int k = find_in_palette(p, num_pal, c);
            if (k >= 0) {
                return plane_any_in_slice(mode, planes, s, e, static_cast<uint8_t>(k));
            }
            const uint8_t* exc_hdr = planes + static_cast<size_t>(mode) * PLANE_BYTES;
            if (load_u16(exc_hdr) == 0) return false;
            uint32_t k_mid = plane_count_slice(mode, planes, s, e, esc_code);
            if (k_mid == 0) return false;
            uint32_t k_pre = (s == 0) ? 0U : plane_count_slice(mode, planes, 0, s, esc_code);
            return simd_exists_byte_slice(exc_hdr + 2 + k_pre, k_mid, c);
        }
        // MODE_SOARLE
        const uint16_t R = load_u16(p);
        const uint8_t* ends = p + 2;
        const uint8_t* vals = ends + static_cast<size_t>(R) * 2;
        const uint16_t r_s = (s == 0) ? 0 : soarle_find_run(ends, R, static_cast<uint16_t>(s));
        const uint16_t r_e = (e == B_SIZE) ? static_cast<uint16_t>(R - 1)
                                           : soarle_find_run(ends, R, static_cast<uint16_t>(e - 1));
        return simd_exists_byte_slice(vals + r_s, static_cast<size_t>(r_e - r_s + 1), c);
    }

    inline bool exists_in_range(size_t l, size_t r, uint8_t target) const {
        if (__builtin_expect(l > r || n == 0 || target >= sigma, 0)) return false;
        if (r >= n) r = n - 1;
        if (l > r) return false;

        const size_t b_l = l / B_SIZE;
        const size_t b_r = r / B_SIZE;
        if (b_l == b_r) {
            if ((b_l + 1) * B_SIZE <= n) {
                uint32_t diff = block_count(b_l + 1, target) - block_count(b_l, target);
                if (diff == 0) return false;
                if (diff == B_SIZE) return true;
            }
            return exists_in_block_slice(b_l, l - b_l * B_SIZE, r - b_l * B_SIZE + 1, target);
        }

        const size_t b_start = (l + B_SIZE - 1) / B_SIZE;
        const size_t b_end = (r + 1) / B_SIZE;
        if (b_end > b_start && block_count(b_end, target) > block_count(b_start, target)) {
            return true;
        }
        if (l < b_start * B_SIZE && exists_in_block_slice(b_l, l - b_l * B_SIZE, B_SIZE, target)) {
            return true;
        }
        if (b_end * B_SIZE <= r && exists_in_block_slice(b_r, 0, r - b_r * B_SIZE + 1, target)) {
            return true;
        }
        return false;
    }

    inline void collect_present_first(size_t l, size_t r, uint64_t present[4]) const {
        collect_present_bytes(l, r, present);
    }

    inline bool intersect_present_bytes(size_t l, size_t r, uint64_t common[4]) const {
        if (__builtin_expect(l > r || n == 0, 0)) {
            common[0] = common[1] = common[2] = common[3] = 0;
            return false;
        }
        if (r >= n) r = n - 1;
        if (l > r) {
            common[0] = common[1] = common[2] = common[3] = 0;
            return false;
        }

        // Mask off any symbols >= sigma immediately
        if (sigma < 256) {
            for (int w = 0; w < 4; ++w) {
                uint32_t base = static_cast<uint32_t>(w * 64);
                if (base >= sigma) {
                    common[w] = 0;
                } else if (base + 64 > sigma) {
                    common[w] &= (1ULL << (sigma - base)) - 1ULL;
                }
            }
            if ((common[0] | common[1] | common[2] | common[3]) == 0) return false;
        }

        const size_t b_l = l / B_SIZE;
        const size_t b_r = r / B_SIZE;

        // Single block: decode block once and intersect (avoids re-decoding per candidate)
        if (b_l == b_r) {
            alignas(32) uint64_t p[4] = {0, 0, 0, 0};
            mark_present_in_block_slice(b_l, l - b_l * B_SIZE, r - b_l * B_SIZE + 1, p);
            return simd_intersect_mask256(common, p);
        }

        const int pop = __builtin_popcountll(common[0]) + __builtin_popcountll(common[1]) +
                        __builtin_popcountll(common[2]) + __builtin_popcountll(common[3]);

        // Multi-block sparse candidate set (<= 4): O(1) block_count check + boundary check only!
        if (pop <= 4) {
            for (int w = 0; w < 4; ++w) {
                uint64_t m = common[w];
                while (m) {
                    int bit = __builtin_ctzll(m);
                    uint8_t c = static_cast<uint8_t>(w * 64 + bit);
                    if (!exists_in_range(l, r, c)) {
                        common[w] &= ~(1ULL << bit);
                    }
                    m &= m - 1;
                }
            }
            return (common[0] | common[1] | common[2] | common[3]) != 0;
        }

        // Multi-block: block-first + word-skipping + tail-skipping!
        const size_t b_start = (l + B_SIZE - 1) / B_SIZE;
        const size_t b_end = (r + 1) / B_SIZE;
        alignas(32) uint64_t block_present[4] = {0, 0, 0, 0};

        if (b_end > b_start) {
            const size_t sb_start = (b_start * B_SIZE) / S_SIZE;
            const size_t sb_end = (b_end * B_SIZE) / S_SIZE;
            const uint16_t* b_s = blk_ptr(b_start);
            const uint16_t* b_e = blk_ptr(b_end);
#if defined(CGD_NO_AVX2)
            if (sb_start == sb_end) {
                for (uint32_t c = 0; c < sigma; c += 8) {
                    if (common[c >> 6] == 0) continue;
                    uint64_t m8 = static_cast<uint64_t>(sse_diff_mask16x8(b_s, b_e, c));
                    block_present[c >> 6] |= (m8 << (c & 63));
                }
            } else {
                const uint32_t* sb_s = sb_ptr(sb_start);
                const uint32_t* sb_e = sb_ptr(sb_end);
                for (uint32_t c = 0; c < sigma; c += 4) {
                    if (common[c >> 6] == 0) continue;
                    uint64_t m4 = static_cast<uint64_t>(sse_diff_mask32x4(sb_s, b_s, sb_e, b_e, c));
                    block_present[c >> 6] |= (m4 << (c & 63));
                }
            }
#else
            if (sb_start == sb_end) {
                for (uint32_t c = 0; c < sigma; c += 16) {
                    if (common[c >> 6] == 0) continue;
                    __m256i vs = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(b_s + c));
                    __m256i ve = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(b_e + c));
                    uint32_t m32 = ~static_cast<uint32_t>(_mm256_movemask_epi8(_mm256_cmpeq_epi16(vs, ve)));
                    uint64_t m16 = static_cast<uint64_t>(_pext_u32(m32, 0x55555555U));
                    block_present[c >> 6] |= (m16 << (c & 63));
                }
            } else {
                const uint32_t* sb_s = sb_ptr(sb_start);
                const uint32_t* sb_e = sb_ptr(sb_end);
                for (uint32_t c = 0; c < sigma; c += 8) {
                    if (common[c >> 6] == 0) continue;
                    __m256i cs = _mm256_add_epi32(
                        _mm256_loadu_si256(reinterpret_cast<const __m256i*>(sb_s + c)),
                        _mm256_cvtepu16_epi32(_mm_loadu_si128(reinterpret_cast<const __m128i*>(b_s + c))));
                    __m256i ce = _mm256_add_epi32(
                        _mm256_loadu_si256(reinterpret_cast<const __m256i*>(sb_e + c)),
                        _mm256_cvtepu16_epi32(_mm_loadu_si128(reinterpret_cast<const __m128i*>(b_e + c))));
                    __m256i eq = _mm256_cmpeq_epi32(cs, ce);
                    uint64_t m8 = (~static_cast<uint32_t>(_mm256_movemask_ps(_mm256_castsi256_ps(eq)))) & 0xFFU;
                    block_present[c >> 6] |= (m8 << (c & 63));
                }
            }
#endif
        }

        alignas(32) uint64_t miss_arr[4];
#if defined(CGD_NO_AVX2)
        for (int w = 0; w < 4; ++w) miss_arr[w] = common[w] & ~block_present[w];
        if ((miss_arr[0] | miss_arr[1] | miss_arr[2] | miss_arr[3]) == 0) return true;
#else
        __m256i vc = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(common));
        __m256i vb = _mm256_load_si256(reinterpret_cast<const __m256i*>(block_present));
        __m256i missing = _mm256_andnot_si256(vb, vc);
        if (_mm256_testz_si256(missing, missing)) return true;
        _mm256_store_si256(reinterpret_cast<__m256i*>(miss_arr), missing);
#endif

        const int n_miss = __builtin_popcountll(miss_arr[0]) + __builtin_popcountll(miss_arr[1]) +
                           __builtin_popcountll(miss_arr[2]) + __builtin_popcountll(miss_arr[3]);
        if (n_miss <= 4) {
            for (int w = 0; w < 4; ++w) {
                uint64_t m = miss_arr[w];
                while (m) {
                    int bit = __builtin_ctzll(m);
                    uint8_t c = static_cast<uint8_t>(w * 64 + bit);
                    bool found = (l < b_start * B_SIZE && exists_in_block_slice(b_l, l - b_l * B_SIZE, B_SIZE, c)) ||
                                 (b_end * B_SIZE <= r && exists_in_block_slice(b_r, 0, r - b_r * B_SIZE + 1, c));
                    if (!found) common[w] &= ~(1ULL << bit);
                    m &= m - 1;
                }
            }
            return (common[0] | common[1] | common[2] | common[3]) != 0;
        }

        if (l < b_start * B_SIZE) {
            mark_present_in_block_slice(b_l, l - b_l * B_SIZE, B_SIZE, block_present);
        }
        if (b_end * B_SIZE <= r) {
            mark_present_in_block_slice(b_r, 0, r - b_r * B_SIZE + 1, block_present);
        }
        return simd_intersect_mask256(common, block_present);
    }

    inline void count_multi_in_block_slice(size_t b, size_t s, size_t e,
                                           const uint8_t* syms, int m, uint32_t* out) const {
        if (s >= e) {
            std::memset(out, 0, static_cast<size_t>(m) * sizeof(uint32_t));
            return;
        }
        const uint8_t mode = block_mode(b);
        const uint8_t* p = block_begin(b);

        if (mode == MODE_CONST) {
            const uint8_t v = p[0];
            const uint32_t len = static_cast<uint32_t>(e - s);
            for (int t = 0; t < m; ++t) out[t] = (syms[t] == v) ? len : 0U;
            return;
        }
        if (mode == MODE_RAW) {
            const uint8_t* ptr = p + s;
            const size_t len = e - s;
            int t = 0;
            for (; t + 4 <= m; t += 4) simd_count_bytes_multi4(ptr, len, syms + t, out + t);
            if (t + 2 <= m) {
                simd_count_bytes_multi2(ptr, len, syms[t], syms[t + 1], out[t], out[t + 1]);
                t += 2;
            }
            if (t < m) out[t] = count_bytes(ptr, len, syms[t]);
            return;
        }
        if (mode <= MODE_TOP7) {
            const uint8_t num_pal = static_cast<uint8_t>((1U << mode) - 1U);
            const uint8_t esc_code = num_pal;
            const uint8_t* planes = p + num_pal;
            const uint8_t* exc_hdr = planes + static_cast<size_t>(mode) * PLANE_BYTES;
            const size_t exc_len = load_u16(exc_hdr);

            uint8_t exc_syms[16];
            int exc_orig[16];
            int n_exc = 0;

            for (int t = 0; t < m; ++t) {
                int k = find_in_palette(p, num_pal, syms[t]);
                if (k >= 0) {
                    out[t] = plane_count_slice(mode, planes, s, e, static_cast<uint8_t>(k));
                } else if (exc_len == 0) {
                    out[t] = 0;
                } else {
                    exc_syms[n_exc] = syms[t];
                    exc_orig[n_exc] = t;
                    ++n_exc;
                }
            }
            if (n_exc > 0) {
                const uint8_t* exc = exc_hdr + 2;
                const uint8_t* slice_ptr;
                uint32_t slice_len;
                if (s == 0) {
                    slice_ptr = exc;
                    slice_len = plane_count_slice(mode, planes, 0, e, esc_code);
                } else if (e == B_SIZE) {
                    slice_len = plane_count_slice(mode, planes, s, B_SIZE, esc_code);
                    slice_ptr = exc + (exc_len - slice_len);
                } else {
                    uint32_t k_pre = plane_count_slice(mode, planes, 0, s, esc_code);
                    slice_len = plane_count_slice(mode, planes, s, e, esc_code);
                    slice_ptr = exc + k_pre;
                }
                uint32_t exc_cnt[16];
                int t = 0;
                for (; t + 4 <= n_exc; t += 4) simd_count_bytes_multi4(slice_ptr, slice_len, exc_syms + t, exc_cnt + t);
                if (t + 2 <= n_exc) {
                    simd_count_bytes_multi2(slice_ptr, slice_len, exc_syms[t], exc_syms[t + 1], exc_cnt[t], exc_cnt[t + 1]);
                    t += 2;
                }
                if (t < n_exc) exc_cnt[t] = count_bytes(slice_ptr, slice_len, exc_syms[t]);
                for (int j = 0; j < n_exc; ++j) out[exc_orig[j]] = exc_cnt[j];
            }
            return;
        }
        // MODE_SOARLE: decode r_s, r_e once and count all m symbols in one pass
        const uint16_t R = load_u16(p);
        const uint8_t* ends = p + 2;
        const uint8_t* vals = ends + static_cast<size_t>(R) * 2;
        const uint16_t r_s = (s == 0) ? 0 : soarle_find_run(ends, R, static_cast<uint16_t>(s));
        const uint16_t r_e = (e == B_SIZE) ? static_cast<uint16_t>(R - 1)
                                           : soarle_find_run(ends, R, static_cast<uint16_t>(e - 1));
        if (r_s == r_e) {
            const uint8_t v = vals[r_s];
            const uint32_t len = static_cast<uint32_t>(e - s);
            for (int t = 0; t < m; ++t) out[t] = (syms[t] == v) ? len : 0U;
            return;
        }
        uint16_t hist[256] = {};
        uint16_t prev = load_u16(ends + static_cast<size_t>(r_s) * 2);
        hist[vals[r_s]] += static_cast<uint16_t>(prev - s);
        for (size_t r = static_cast<size_t>(r_s) + 1; r < r_e; ++r) {
            uint16_t cur = load_u16(ends + r * 2);
            hist[vals[r]] += static_cast<uint16_t>(cur - prev);
            prev = cur;
        }
        hist[vals[r_e]] += static_cast<uint16_t>(e - prev);
        for (int t = 0; t < m; ++t) out[t] = hist[syms[t]];
    }

    inline void rank_multi_at(size_t pos, const uint8_t* syms, int m, uint32_t* out) const {
        if (__builtin_expect(pos == 0 || n == 0, 0)) {
            std::memset(out, 0, static_cast<size_t>(m) * sizeof(uint32_t));
            return;
        }
        if (__builtin_expect(pos > n, 0)) pos = n;

        const size_t b_idx = pos / B_SIZE;
        const size_t offset = pos - b_idx * B_SIZE;
        const size_t sb_idx = pos / S_SIZE;
        const uint32_t* sb_cur = sb_ptr(sb_idx);
        const uint16_t* b_cur = blk_ptr(b_idx);

        if (offset == 0) {
            for (int t = 0; t < m; ++t) {
                uint8_t c = syms[t];
                out[t] = (c < sigma) ? (sb_cur[c] + b_cur[c]) : 0U;
            }
            return;
        }

        const bool has_full_block = ((b_idx + 1) * B_SIZE <= n);
        const bool backward = (offset > B_SIZE / 2 && has_full_block);

        uint8_t act_syms[16];
        int act_orig[16];
        uint32_t act_ref[16];
        int n_act = 0;

        if (has_full_block) {
            const size_t next_b = b_idx + 1;
            const uint32_t* sb_next = ((next_b * B_SIZE) % S_SIZE == 0) ? sb_ptr(sb_idx + 1) : sb_cur;
            const uint16_t* b_next = blk_ptr(next_b);

            for (int t = 0; t < m; ++t) {
                uint8_t c = syms[t];
                if (c >= sigma) {
                    out[t] = 0;
                    continue;
                }
                const uint32_t base = sb_cur[c] + b_cur[c];
                const uint32_t next = sb_next[c] + b_next[c];
                if (base == next) {
                    out[t] = base;
                } else if (next - base == B_SIZE) {
                    out[t] = base + static_cast<uint32_t>(offset);
                } else {
                    act_syms[n_act] = c;
                    act_orig[n_act] = t;
                    act_ref[n_act] = backward ? next : base;
                    ++n_act;
                }
            }
            if (n_act == 0) return;

            uint32_t cnt[16];
            if (backward) {
                count_multi_in_block_slice(b_idx, offset, B_SIZE, act_syms, n_act, cnt);
                for (int j = 0; j < n_act; ++j) out[act_orig[j]] = act_ref[j] - cnt[j];
            } else {
                count_multi_in_block_slice(b_idx, 0, offset, act_syms, n_act, cnt);
                for (int j = 0; j < n_act; ++j) out[act_orig[j]] = act_ref[j] + cnt[j];
            }
            return;
        }

        // Trailing partial block
        uint32_t cnt[16];
        count_multi_in_block_slice(b_idx, 0, offset, syms, m, cnt);
        for (int t = 0; t < m; ++t) {
            uint8_t c = syms[t];
            out[t] = (c < sigma) ? (sb_cur[c] + b_cur[c] + cnt[t]) : 0U;
        }
    }

    inline void rank_pair_multi(size_t l, size_t r_plus_1, const uint8_t* syms, int m,
                                uint32_t* out_l, uint32_t* out_r) const {
        rank_multi_at(l, syms, m, out_l);
        if (__builtin_expect(l >= r_plus_1, 0)) {
            std::memcpy(out_r, out_l, static_cast<size_t>(m) * sizeof(uint32_t));
            return;
        }
        if (r_plus_1 > n) r_plus_1 = n;
        const size_t b_l = l / B_SIZE;
        const size_t b_r = (r_plus_1 - 1) / B_SIZE;
        if (b_l == b_r) {
            uint32_t cnt[16];
            count_multi_in_block_slice(b_l, l - b_l * B_SIZE, r_plus_1 - b_l * B_SIZE, syms, m, cnt);
            for (int t = 0; t < m; ++t) out_r[t] = out_l[t] + cnt[t];
            return;
        }
        rank_multi_at(r_plus_1, syms, m, out_r);
    }

    inline void rank_pair_all(size_t l, size_t r_plus_1, uint32_t out_l[256], uint32_t out_r[256]) const {
        rank_all_at(l, out_l);
        if (__builtin_expect(l >= r_plus_1, 0)) {
            std::memcpy(out_r, out_l, 256 * sizeof(uint32_t));
            return;
        }
        if (r_plus_1 > n) r_plus_1 = n;
        const size_t span = r_plus_1 - l;
        const size_t offset_r = r_plus_1 % B_SIZE;
        const size_t dist_r = std::min(offset_r, B_SIZE - offset_r);
        if (l / B_SIZE == (r_plus_1 - 1) / B_SIZE && span <= dist_r) {
            std::memcpy(out_r, out_l, 256 * sizeof(uint32_t));
            const size_t b_l = l / B_SIZE;
            accumulate_block_hist(b_l, l - b_l * B_SIZE, r_plus_1 - b_l * B_SIZE, out_r);
            return;
        }
        rank_all_at(r_plus_1, out_r);
    }

    inline void prefetch_data_at(size_t pos) const {
        if (pos < n) {
            __builtin_prefetch(&blk_rel_meta[pos / B_SIZE], 0, 1);
            __builtin_prefetch(&sb_payload_off[pos / S_SIZE], 0, 1);
        }
    }

    inline void prefetch_payload_at(size_t pos, bool is_range) const {
        if (pos < n) {
            const size_t blk = pos / B_SIZE;
            const uint8_t* p = block_begin(blk);
            __builtin_prefetch(p, 0, 0);
            if (block_mode(blk) == MODE_RAW) {
                __builtin_prefetch(p + (pos & (B_SIZE - 1)), 0, 0);
            }
            if (is_range) {
                __builtin_prefetch(blk_ptr(blk), 0, 1);
            }
        }
    }

    inline void prefetch_rank_endpoints(size_t l, size_t r_plus_1) const {
        auto pf = [&](size_t pos) {
            if (pos == 0 || pos > n) return;
            const size_t b_idx = pos / B_SIZE;
            const size_t sb_idx = pos / S_SIZE;
            __builtin_prefetch(&blk_rel_meta[b_idx], 0, 1);
            __builtin_prefetch(&sb_payload_off[sb_idx], 0, 1);
            __builtin_prefetch(blk_ptr(b_idx), 0, 1);
        };
        pf(l);
        pf(r_plus_1);
    }

    size_t serialize(std::ostream& out) const {
        size_t written = 0;
        out.write(reinterpret_cast<const char*>(&n), sizeof(n));
        written += sizeof(n);
        out.write(reinterpret_cast<const char*>(&sigma), sizeof(sigma));
        written += sizeof(sigma);
        written += write_pod_vec(superblocks, out);
        written += write_pod_vec(blocks, out);
        written += write_pod_vec(sb_payload_off, out);
        written += write_pod_vec(blk_rel_meta, out);
        written += write_pod_vec(payload, out);
        return written;
    }

    void load(std::istream& in) {
        in.read(reinterpret_cast<char*>(&n), sizeof(n));
        in.read(reinterpret_cast<char*>(&sigma), sizeof(sigma));
        read_pod_vec(superblocks, in);
        read_pod_vec(blocks, in);
        read_pod_vec(sb_payload_off, in);
        read_pod_vec(blk_rel_meta, in);
        read_pod_vec(payload, in);
    }

    size_t space_bytes() const {
        return superblocks.size() * sizeof(uint32_t) +
               blocks.size() * sizeof(uint16_t) +
               sb_payload_off.size() * sizeof(uint64_t) +
               blk_rel_meta.size() * sizeof(uint16_t) +
               payload.size();
    }
};

} // namespace cgd::ring::detail

#undef CGD_ALWAYS_INLINE
#if (defined(__GNUC__) || defined(__clang__)) && !defined(CGD_NO_AVX2)
#pragma GCC pop_options
#endif

#endif // CGD_RING_STORAGE_BYTE_LEVEL_HPP
