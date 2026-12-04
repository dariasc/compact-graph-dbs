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
#include <cgd/ring/storage/interval.hpp>

namespace cgd::ring::detail {

// Accumulate 256-element frequency table for byte_levels[0] in range [left, right]
template <size_t B_SIZE, template <size_t, size_t> class ByteRank>
inline void count_byte_level(const byte_wm<B_SIZE, ByteRank>& wm, uint64_t left, uint64_t right, uint32_t counts[256]) {
    wm.byte_levels[0].index.count_histogram_in_slice(left, right, counts);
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
template <size_t B_SIZE, template <size_t, size_t> class ByteRank>
inline void approx_intersect_bwd(uint64_t k, const bwt_interval& I, const byte_bwt<B_SIZE, ByteRank>& bwt_tgt,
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
        wm.byte_levels[0].index.count_buckets_in_slice(left, right, shift, num_buckets, res.data());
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
template <class BWT_SRC, size_t B_SIZE, template <size_t, size_t> class ByteRank>
inline void approx_intersect_fwd(uint64_t k, uint64_t src_value, const BWT_SRC& bwt_src,
                                 const byte_bwt<B_SIZE, ByteRank>& bwt_tgt, std::vector<uint64_t>& res) {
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

} // namespace cgd::ring::detail

#endif // CGD_RING_QUERY_APPROX_INTERSECT_HPP
