#ifndef CGD_RING_QUERY_APPROX_INTERSECT_HPP
#define CGD_RING_QUERY_APPROX_INTERSECT_HPP

#include <algorithm>
#include <array>
#include <cassert>
#include <cstdint>
#include <queue>
#include <vector>

#include <cgd/ring/storage/bwt.hpp>
#include <cgd/ring/storage/byte_bwt.hpp>
#include <cgd/ring/storage/hybrid_bwt.hpp>
#include <cgd/ring/storage/interval.hpp>

namespace cgd::ring::detail {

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

    uint32_t counts[256] = {0};
    if (left == 0 && right + 1 == wm.size()) {
        for (int c = 0; c < 256; ++c) {
            counts[c] = static_cast<uint32_t>(wm.byte_levels[0].C[c + 1] - wm.byte_levels[0].C[c]);
        }
    } else {
        count_byte_level(wm, left, right, counts);
    }

    const size_t num_parts = res.size();
    const int raw_w = (wm.max_val == 0) ? 1 : (64 - __builtin_clzll(wm.max_val));
    const int active_bits = std::max(1, raw_w - (wm.k_byte - 1) * 8);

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
        uint32_t counts[256] = {0};
        if (left == 0 && right + 1 == wm.size()) {
            for (int c = 0; c < 256; ++c) {
                counts[c] = static_cast<uint32_t>(wm.byte_levels[0].C[c + 1] - wm.byte_levels[0].C[c]);
            }
        } else {
            count_hybrid_byte_level(wm, 0, left, right, counts);
        }
        const size_t num_parts = res.size();
        const size_t shift = (k <= 8) ? (8 - k) : 0;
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
