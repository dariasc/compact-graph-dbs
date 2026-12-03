#ifndef CGD_RING_QUERY_APPROX_INTERSECT_HPP
#define CGD_RING_QUERY_APPROX_INTERSECT_HPP

#include <algorithm>
#include <array>
#include <cassert>
#include <cstdint>
#if defined(__AVX2__)
#include <immintrin.h>
#endif
#include <queue>
#include <vector>

#include <cgd/ring/storage/bwt.hpp>
#include <cgd/ring/storage/byte_bwt.hpp>
#include <cgd/ring/storage/hybrid_bwt.hpp>
#include <cgd/ring/storage/interval.hpp>

namespace cgd::ring::detail {

#if defined(__AVX2__)
// Count up to 8 top-bit prefix buckets directly in AVX2 without building a 256-bin histogram.
inline void scan_avx2_8buckets(const uint8_t* ptr, size_t len, size_t shift, size_t num_buckets, uint64_t* res) {
    if (len == 0 || num_buckets == 0) return;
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

    // Flush every <= 128 iterations (4096 bytes) so 8-bit lane counters never overflow 255.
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
        // BidirectionalByteRank::build pads data with +64 bytes, so a 32-byte tail load is safe.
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
}

template <size_t B_SIZE, class ByteIndex>
inline void count_byte_buckets_avx2(const ByteIndex& b_index, uint64_t left, uint64_t right,
                                    size_t shift, size_t num_buckets, uint64_t* res) {
    const uint8_t* ptr = b_index.data.data();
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
        const size_t pos_start = b_start * B_SIZE;
        const size_t sb_start = pos_start / 65536;
        const size_t pos_end = b_end * B_SIZE;
        const size_t sb_end = pos_end / 65536;
        const size_t span = size_t(1) << shift;
        const size_t limit = std::min<size_t>(8, num_buckets);
        const uint32_t* sb_s = b_index.superblocks[sb_start].count;
        const uint32_t* sb_e = b_index.superblocks[sb_end].count;
        const uint16_t* b_s = b_index.blocks[b_start].count;
        const uint16_t* b_e = b_index.blocks[b_end].count;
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
    }
}
#endif

// Accumulate 256-element frequency table for byte_levels[0] in range [left, right]
template <size_t B_SIZE>
inline void count_byte_level(const byte_wm<B_SIZE>& wm, uint64_t left, uint64_t right, uint32_t counts[256]) {
    const auto& b_index = wm.byte_levels[0].index;
    const uint64_t len = right - left + 1;
    if (len < 2 * B_SIZE) {
        const uint8_t* ptr = b_index.data.data();
        for (uint64_t i = left; i <= right; ++i) {
            counts[ptr[i]]++;
        }
        return;
    }

    const size_t b_start = (left + B_SIZE - 1) / B_SIZE;
    const size_t b_end = (right + 1) / B_SIZE;

    const uint8_t* ptr = b_index.data.data();
    for (size_t i = left; i < b_start * B_SIZE; ++i) {
        counts[ptr[i]]++;
    }
    for (size_t i = b_end * B_SIZE; i <= right; ++i) {
        counts[ptr[i]]++;
    }

    if (b_end > b_start) {
        const size_t pos_start = b_start * B_SIZE;
        const size_t sb_start = pos_start / 65536;
        const size_t pos_end = b_end * B_SIZE;
        const size_t sb_end = pos_end / 65536;

        for (int c = 0; c < 256; ++c) {
            uint32_t c_start = b_index.superblocks[sb_start].count[c] + b_index.blocks[b_start].count[c];
            uint32_t c_end = b_index.superblocks[sb_end].count[c] + b_index.blocks[b_end].count[c];
            counts[c] += (c_end - c_start);
        }
    }
}

// Overload for hybrid_wm ByteLevel
template <size_t B_SIZE>
inline void count_hybrid_byte_level(const hybrid_wm<B_SIZE>& wm, size_t lvl, uint64_t left, uint64_t right, uint32_t counts[256]) {
    const auto& b_index = wm.byte_levels[lvl].index;
    const uint64_t len = right - left + 1;
    if (len < 2 * B_SIZE) {
        const uint8_t* ptr = b_index.data.data();
        for (uint64_t i = left; i <= right; ++i) {
            counts[ptr[i]]++;
        }
        return;
    }

    const size_t b_start = (left + B_SIZE - 1) / B_SIZE;
    const size_t b_end = (right + 1) / B_SIZE;

    const uint8_t* ptr = b_index.data.data();
    for (size_t i = left; i < b_start * B_SIZE; ++i) {
        counts[ptr[i]]++;
    }
    for (size_t i = b_end * B_SIZE; i <= right; ++i) {
        counts[ptr[i]]++;
    }

    if (b_end > b_start) {
        const size_t pos_start = b_start * B_SIZE;
        const size_t sb_start = pos_start / 65536;
        const size_t pos_end = b_end * B_SIZE;
        const size_t sb_end = pos_end / 65536;

        for (int c = 0; c < 256; ++c) {
            uint32_t c_start = b_index.superblocks[sb_start].count[c] + b_index.blocks[b_start].count[c];
            uint32_t c_end = b_index.superblocks[sb_end].count[c] + b_index.blocks[b_end].count[c];
            counts[c] += (c_end - c_start);
        }
    }
}

// -------------------------------------------------------------
// approx_intersect_bwd
// -------------------------------------------------------------

// 1. SDSL Binary BWT (bwt<...>, bwt_plain, bwt_rrr)
template <class BWT>
inline void approx_intersect_bwd(uint64_t k, const bwt_interval& I, const BWT& bwt_tgt,
                                 std::vector<uint64_t>& res) {
    if (I.left() > I.right()) return;
    const auto& wm = bwt_tgt.get_wm();
    if (wm.size() == 0) return;
    assert(k <= wm.max_level && "intersection depth exceeds wavelet-matrix depth");

    typedef typename BWT::wm_type::node_type node_type;
    struct nr_type {
        node_type node;
        sdsl::range_type range;
    };

    nr_type v;
    sdsl::range_type left_range, right_range;
    uint64_t rnk = 0, i = 0;

    std::queue<nr_type> nodes;
    nodes.emplace(nr_type{wm.root(), {I.left(), I.right()}});
    while (!nodes.empty()) {
        v = nodes.front();
        nodes.pop();
        if (v.node.level < k) {
            auto children = wm.my_expand(v.node, v.range, left_range, right_range, rnk);
            nodes.emplace(nr_type{children[0], left_range});
            nodes.emplace(nr_type{children[1], right_range});
        } else {
            if (i < res.size()) {
                res[i++] = sdsl::size(v.range);
            }
        }
    }
}

// 2. Byte BWT
template <size_t B_SIZE>
inline void approx_intersect_bwd(uint64_t k, const bwt_interval& I, const byte_bwt<B_SIZE>& bwt_tgt,
                                 std::vector<uint64_t>& res) {
    if (I.left() > I.right()) return;
    const auto& wm = bwt_tgt.get_wm();
    if (wm.empty() || res.empty()) return;

    uint64_t left = I.left();
    uint64_t right = std::min(I.right(), static_cast<uint64_t>(wm.size() - 1));
    if (left > right) return;

    const size_t num_parts = res.size();
    const int raw_w = (wm.max_val == 0) ? 1 : (64 - __builtin_clzll(wm.max_val));
    const int active_bits = std::max(1, raw_w - (wm.k_byte - 1) * 8);

#if defined(__AVX2__)
    if (!(left == 0 && right + 1 == wm.size()) && static_cast<int>(k) <= active_bits && k <= 3) {
        const size_t shift = active_bits - k;
        const size_t num_buckets = std::min<size_t>(size_t(1) << k, num_parts);
        count_byte_buckets_avx2<B_SIZE>(wm.byte_levels[0].index, left, right, shift, num_buckets, res.data());
        return;
    }
#endif

    uint32_t counts[256] = {0};
    if (left == 0 && right + 1 == wm.size()) {
        for (int c = 0; c < 256; ++c) {
            counts[c] = static_cast<uint32_t>(wm.byte_levels[0].C[c + 1] - wm.byte_levels[0].C[c]);
        }
    } else {
        count_byte_level(wm, left, right, counts);
    }

    if (static_cast<int>(k) <= active_bits) {
        const size_t shift = active_bits - k;
        for (int c = 0; c < 256; ++c) {
            size_t part = c >> shift;
            if (part < num_parts) {
                res[part] += counts[c];
            }
        }
    } else {
        const size_t shift = k - active_bits;
        for (int c = 0; c < 256; ++c) {
            size_t part = static_cast<size_t>(c) << shift;
            if (part < num_parts) {
                res[part] += counts[c];
            }
        }
    }
}

// 3. Hybrid BWT
template <size_t B_SIZE>
inline void approx_intersect_bwd(uint64_t k, const bwt_interval& I, const hybrid_bwt<B_SIZE>& bwt_tgt,
                                 std::vector<uint64_t>& res) {
    if (I.left() > I.right()) return;
    const auto& wm = bwt_tgt.get_wm();
    if (wm.empty() || res.empty()) return;

    uint64_t left = I.left();
    uint64_t right = std::min(I.right(), static_cast<uint64_t>(wm.size() - 1));
    if (left > right) return;

    if (wm.r_bin == 0) {
        const size_t num_parts = res.size();
        const size_t shift = (k <= 8) ? (8 - k) : 0;
#if defined(__AVX2__)
        if (!(left == 0 && right + 1 == wm.size()) && k <= 3) {
            const size_t num_buckets = std::min<size_t>(size_t(1) << k, num_parts);
            count_byte_buckets_avx2<B_SIZE>(wm.byte_levels[0].index, left, right, shift, num_buckets, res.data());
            return;
        }
#endif
        uint32_t counts[256] = {0};
        if (left == 0 && right + 1 == wm.size()) {
            for (int c = 0; c < 256; ++c) {
                counts[c] = static_cast<uint32_t>(wm.byte_levels[0].C[c + 1] - wm.byte_levels[0].C[c]);
            }
        } else {
            count_hybrid_byte_level(wm, 0, left, right, counts);
        }
        for (int c = 0; c < 256; ++c) {
            size_t part = c >> shift;
            if (part < num_parts) res[part] += counts[c];
        }
        return;
    }

    if (k <= static_cast<uint64_t>(wm.r_bin)) {
        struct item {
            uint64_t l;
            uint64_t r;
            uint32_t depth;
            uint64_t prefix;
        };
        std::queue<item> q;
        q.push({left, right, 0, 0});
        while (!q.empty()) {
            auto curr = q.front();
            q.pop();
            if (curr.depth == k) {
                if (curr.prefix < res.size()) {
                    res[curr.prefix] = (curr.r >= curr.l) ? (curr.r - curr.l + 1) : 0;
                }
            } else {
                if (curr.l > curr.r) {
                    q.push({1, 0, curr.depth + 1, curr.prefix << 1U});
                    q.push({1, 0, curr.depth + 1, (curr.prefix << 1U) | 1U});
                } else {
                    uint64_t z_l = wm.bin_levels[curr.depth].rank0(curr.l);
                    uint64_t z_r = wm.bin_levels[curr.depth].rank0(curr.r + 1);
                    uint64_t zeros = z_r - z_l;
                    uint64_t ones = (curr.r - curr.l + 1) - zeros;

                    if (zeros > 0) {
                        q.push({z_l, z_r - 1, curr.depth + 1, curr.prefix << 1U});
                    } else {
                        q.push({1, 0, curr.depth + 1, curr.prefix << 1U});
                    }

                    if (ones > 0) {
                        uint64_t o_l = curr.l - z_l;
                        uint64_t o_r = curr.r + 1 - z_r;
                        uint64_t base = wm.bin_levels[curr.depth].zeros_count;
                        q.push({base + o_l, base + o_r - 1, curr.depth + 1, (curr.prefix << 1U) | 1U});
                    } else {
                        q.push({1, 0, curr.depth + 1, (curr.prefix << 1U) | 1U});
                    }
                }
            }
        }
        return;
    }

    // k > r_bin: BFS down to r_bin, then inspect byte_levels[0]
    struct bin_leaf {
        uint64_t l;
        uint64_t r;
        uint64_t prefix;
    };
    std::vector<bin_leaf> leaves;
    struct item {
        uint64_t l;
        uint64_t r;
        uint32_t depth;
        uint64_t prefix;
    };
    std::queue<item> q;
    q.push({left, right, 0, 0});
    while (!q.empty()) {
        auto curr = q.front();
        q.pop();
        if (curr.depth == static_cast<uint32_t>(wm.r_bin)) {
            leaves.push_back({curr.l, curr.r, curr.prefix});
        } else {
            if (curr.l > curr.r) {
                q.push({1, 0, curr.depth + 1, curr.prefix << 1U});
                q.push({1, 0, curr.depth + 1, (curr.prefix << 1U) | 1U});
            } else {
                uint64_t z_l = wm.bin_levels[curr.depth].rank0(curr.l);
                uint64_t z_r = wm.bin_levels[curr.depth].rank0(curr.r + 1);
                uint64_t zeros = z_r - z_l;
                uint64_t ones = (curr.r - curr.l + 1) - zeros;

                if (zeros > 0) {
                    q.push({z_l, z_r - 1, curr.depth + 1, curr.prefix << 1U});
                } else {
                    q.push({1, 0, curr.depth + 1, curr.prefix << 1U});
                }

                if (ones > 0) {
                    uint64_t o_l = curr.l - z_l;
                    uint64_t o_r = curr.r + 1 - z_r;
                    uint64_t base = wm.bin_levels[curr.depth].zeros_count;
                    q.push({base + o_l, base + o_r - 1, curr.depth + 1, (curr.prefix << 1U) | 1U});
                } else {
                    q.push({1, 0, curr.depth + 1, (curr.prefix << 1U) | 1U});
                }
            }
        }
    }

    const size_t rem_bits = k - wm.r_bin;
    const size_t byte_shift = (rem_bits <= 8) ? (8 - rem_bits) : 0;
    const size_t num_parts = res.size();

    for (const auto& leaf : leaves) {
        if (leaf.l <= leaf.r) {
            uint32_t counts[256] = {0};
            count_hybrid_byte_level(wm, 0, leaf.l, leaf.r, counts);
            for (int c = 0; c < 256; ++c) {
                if (counts[c] > 0) {
                    size_t part = (leaf.prefix << rem_bits) | (c >> byte_shift);
                    if (part < num_parts) {
                        res[part] += counts[c];
                    }
                }
            }
        }
    }
}

// -------------------------------------------------------------
// approx_intersect_fwd
// -------------------------------------------------------------

// 1. SDSL Binary BWT
template <class BWT_SRC, class BWT_TGT>
inline void approx_intersect_fwd(uint64_t k, uint64_t src_value, const BWT_SRC& bwt_src,
                                 const BWT_TGT& bwt_tgt, std::vector<uint64_t>& res) {
    typedef typename BWT_TGT::wm_type::node_type node_type;
    node_type v;
    uint64_t rnk, p_rnk = 0, i = 0;

    const auto& wm = bwt_tgt.get_wm();
    if (wm.size() == 0 || res.empty()) return;
    assert(k <= wm.max_level && "intersection depth exceeds wavelet-matrix depth");

    std::queue<node_type> nodes;
    nodes.emplace(wm.root());
    while (!nodes.empty()) {
        v = nodes.front();
        nodes.pop();
        if (v.level < k) {
            auto children = wm.expand(v);
            nodes.emplace(children[0]);
            nodes.emplace(children[1]);
        } else {
            if (i < res.size()) {
                res[i++] = v.size;
            }
        }
    }

    uint64_t r = 0, l = 0;
    for (i = 0; i < res.size(); ++i) {
        r = res[i] + l;
        rnk = bwt_src.ranky(r, src_value);
        res[i] = rnk - p_rnk;
        p_rnk = rnk;
        l = r;
    }
}

// 2. Byte BWT
template <class BWT_SRC, size_t B_SIZE>
inline void approx_intersect_fwd(uint64_t k, uint64_t src_value, const BWT_SRC& bwt_src,
                                 const byte_bwt<B_SIZE>& bwt_tgt, std::vector<uint64_t>& res) {
    const auto& wm = bwt_tgt.get_wm();
    if (wm.empty() || res.empty()) return;

    std::vector<uint64_t> part_sizes(res.size(), 0);
    const size_t num_parts = res.size();
    const int raw_w = (wm.max_val == 0) ? 1 : (64 - __builtin_clzll(wm.max_val));
    const int active_bits = std::max(1, raw_w - (wm.k_byte - 1) * 8);

    if (static_cast<int>(k) <= active_bits) {
        const size_t shift = active_bits - k;
        for (int c = 0; c < 256; ++c) {
            size_t part = c >> shift;
            if (part < num_parts) {
                part_sizes[part] += (wm.byte_levels[0].C[c + 1] - wm.byte_levels[0].C[c]);
            }
        }
    } else {
        const size_t shift = k - active_bits;
        for (int c = 0; c < 256; ++c) {
            size_t part = static_cast<size_t>(c) << shift;
            if (part < num_parts) {
                part_sizes[part] += (wm.byte_levels[0].C[c + 1] - wm.byte_levels[0].C[c]);
            }
        }
    }

    uint64_t r = 0, l = 0, p_rnk = 0;
    for (size_t i = 0; i < res.size(); ++i) {
        r = part_sizes[i] + l;
        uint64_t rnk = bwt_src.ranky(r, src_value);
        res[i] = rnk - p_rnk;
        p_rnk = rnk;
        l = r;
    }
}

// 3. Hybrid BWT
template <class BWT_SRC, size_t B_SIZE>
inline void approx_intersect_fwd(uint64_t k, uint64_t src_value, const BWT_SRC& bwt_src,
                                 const hybrid_bwt<B_SIZE>& bwt_tgt, std::vector<uint64_t>& res) {
    const auto& wm = bwt_tgt.get_wm();
    if (wm.empty() || res.empty()) return;

    std::vector<uint64_t> part_sizes(res.size(), 0);
    bwt_interval full_int(0, wm.size() - 1);
    approx_intersect_bwd(k, full_int, bwt_tgt, part_sizes);

    uint64_t r = 0, l = 0, p_rnk = 0;
    for (size_t i = 0; i < res.size(); ++i) {
        r = part_sizes[i] + l;
        uint64_t rnk = bwt_src.ranky(r, src_value);
        res[i] = rnk - p_rnk;
        p_rnk = rnk;
        l = r;
    }
}

} // namespace cgd::ring::detail

#endif // CGD_RING_QUERY_APPROX_INTERSECT_HPP
