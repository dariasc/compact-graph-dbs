#ifndef CGD_RPQ_BACKENDS_RING_WAVELET_HPP
#define CGD_RPQ_BACKENDS_RING_WAVELET_HPP

#include <algorithm>
#include <array>
#include <cstdint>
#include <utility>
#include <vector>

#include <cgd/ring/index.hpp>
#include <cgd/ring/unidirectional_index.hpp>
#include <cgd/rpq/backends/capabilities.hpp>

namespace cgd::rpq {
namespace detail {

template <class WaveletMatrix, class Allow, class Callback>
void visit_wavelet_range(const WaveletMatrix& wavelet, const typename WaveletMatrix::node_type& node,
                         const sdsl::range_type& range, uint64_t tree_position, Allow& allow, Callback& callback) {
    if (sdsl::empty(range) || !allow(wavelet.max_level, tree_position)) {
        return;
    }
    if (wavelet.is_leaf(node)) {
        callback(wavelet.sym(node), range[0], range[1]);
        return;
    }

    std::array<sdsl::range_type, 2> child_ranges;
    typename WaveletMatrix::size_type rank_offset = 0;
    const auto children = wavelet.my_expand(node, range, child_ranges[0], child_ranges[1], rank_offset);
    visit_wavelet_range(wavelet, children[0], child_ranges[0], tree_position << 1U, allow, callback);
    visit_wavelet_range(wavelet, children[1], child_ranges[1], (tree_position << 1U) | 1U, allow, callback);
}

template <size_t B_SIZE, template <size_t, size_t> class ByteRank, class Allow, class Callback>
void visit_byte_wm_level(const cgd::ring::byte_wm<B_SIZE, ByteRank>& wm, int d, uint64_t l, uint64_t r,
                         uint64_t prefix, uint64_t bit_depth, Allow& allow, Callback& callback) {
    if (l > r) return;
    if (l == r) {
        uint64_t idx = l;
        uint64_t sym = prefix;
        uint64_t cur_depth = bit_depth;
        for (int ld = d; ld < static_cast<int>(wm.total_levels); ++ld) {
            const uint8_t b = wm.byte_levels[ld].index.access(idx);
            sym = (sym << 8U) | b;
            cur_depth += 8;
            if (ld + 1 < static_cast<int>(wm.total_levels)) {
                if (!allow(wm.w, (1ULL << cur_depth) | sym)) {
                    return;
                }
                idx = wm.byte_levels[ld].C[b] + wm.byte_levels[ld].index.rank(b, idx);
            }
        }
        if (allow(wm.w, (1ULL << wm.w) | sym)) {
            callback(sym, idx, idx);
        }
        return;
    }
    int l_byte = d;
    uint64_t present[4];
    wm.byte_levels[l_byte].index.collect_present_bytes(l, r, present);

    if (d + 1 == static_cast<int>(wm.total_levels)) {
        struct leaf_cand {
            uint64_t sym;
            uint64_t leaf_pos;
        };
        std::array<leaf_cand, 256> cands;
        size_t n_cands = 0;
        for (int word = 0; word < 4; ++word) {
            uint64_t mask = present[word];
            while (mask) {
                int bit = __builtin_ctzll(mask);
                uint8_t b = static_cast<uint8_t>(word * 64 + bit);
                uint64_t sym = (prefix << 8U) | b;
                uint64_t leaf_pos = (1ULL << wm.w) | sym;
                cands[n_cands++] = {sym, leaf_pos};
                mask &= mask - 1;
            }
        }
        constexpr size_t PREFETCH_DIST = 8;
        for (size_t j = 0; j < n_cands; ++j) {
            if constexpr (requires { allow.prefetch(wm.w, cands[j + PREFETCH_DIST].leaf_pos); }) {
                if (j + PREFETCH_DIST < n_cands) {
                    allow.prefetch(wm.w, cands[j + PREFETCH_DIST].leaf_pos);
                }
            }
            if (allow(wm.w, cands[j].leaf_pos)) {
                callback(cands[j].sym, l, r);
            }
        }
        return;
    }

    struct child_cand {
        uint8_t b;
        uint64_t child_prefix;
        uint64_t child_bit_depth;
        uint64_t child_pos;
    };
    std::array<child_cand, 256> cands;
    size_t n_cands = 0;
    for (int word = 0; word < 4; ++word) {
        uint64_t mask = present[word];
        while (mask) {
            int bit = __builtin_ctzll(mask);
            uint8_t b = static_cast<uint8_t>(word * 64 + bit);
            uint64_t child_prefix = (prefix << 8U) | b;
            uint64_t child_bit_depth = bit_depth + 8;
            uint64_t child_pos = (1ULL << child_bit_depth) | child_prefix;
            cands[n_cands++] = {b, child_prefix, child_bit_depth, child_pos};
            mask &= mask - 1;
        }
    }

    std::array<child_cand, 256> allowed_cands;
    size_t n_allowed = 0;
    constexpr size_t PREFETCH_DIST = 8;
    for (size_t j = 0; j < n_cands; ++j) {
        if constexpr (requires { allow.prefetch(wm.w, cands[j + PREFETCH_DIST].child_pos); }) {
            if (j + PREFETCH_DIST < n_cands) {
                allow.prefetch(wm.w, cands[j + PREFETCH_DIST].child_pos);
            }
        }
        if (allow(wm.w, cands[j].child_pos)) {
            allowed_cands[n_allowed++] = cands[j];
        }
    }

    if (n_allowed >= 8) {
        alignas(32) uint32_t ranks_l[256], ranks_r[256];
        wm.byte_levels[l_byte].index.rank_all_at(l, ranks_l);
        wm.byte_levels[l_byte].index.rank_all_at(r + 1, ranks_r);
        for (size_t j = 0; j < n_allowed; ++j) {
            const uint8_t b = allowed_cands[j].b;
            const uint64_t rl = ranks_l[b];
            const uint64_t rr = ranks_r[b];
            if (rr > rl) {
                visit_byte_wm_level(wm, d + 1, wm.byte_levels[l_byte].C[b] + rl,
                                    wm.byte_levels[l_byte].C[b] + rr - 1,
                                    allowed_cands[j].child_prefix, allowed_cands[j].child_bit_depth, allow, callback);
            }
        }
    } else {
        for (size_t j = 0; j < n_allowed; ++j) {
            auto [rl, rr] = wm.byte_levels[l_byte].index.rank_pair(allowed_cands[j].b, l, r + 1);
            if (rr > rl) {
                visit_byte_wm_level(wm, d + 1, wm.byte_levels[l_byte].C[allowed_cands[j].b] + rl,
                                    wm.byte_levels[l_byte].C[allowed_cands[j].b] + rr - 1,
                                    allowed_cands[j].child_prefix, allowed_cands[j].child_bit_depth, allow, callback);
            }
        }
    }
}

template <size_t B_SIZE, template <size_t, size_t> class ByteRank, class Allow, class Callback>
void visit_byte_wm_bfs(const cgd::ring::byte_wm<B_SIZE, ByteRank>& wm, uint64_t left, uint64_t right,
                       Allow& allow, Callback& callback) {
    if (left > right || wm.n == 0) return;
    if (!allow(wm.w, 1)) return;

    struct level_entry {
        uint64_t l;
        uint64_t r;
        uint64_t prefix;
        uint64_t bit_depth;
    };

    std::vector<level_entry> current_level;
    std::vector<level_entry> next_level;
    current_level.push_back({left, right, 0, 0});

    const size_t total_levels = wm.total_levels;

    for (size_t d = 0; d < total_levels; ++d) {
        if (current_level.empty()) break;
        const bool is_leaf = (d + 1 == total_levels);
        const auto& byte_level = wm.byte_levels[d];

        if (is_leaf) {
            struct leaf_cand {
                uint64_t sym;
                uint64_t leaf_pos;
                uint64_t l;
                uint64_t r;
            };
            std::vector<leaf_cand> leaves;
            for (const auto& entry : current_level) {
                uint64_t present[4];
                byte_level.index.collect_present_bytes(entry.l, entry.r, present);
                for (int word = 0; word < 4; ++word) {
                    uint64_t mask = present[word];
                    while (mask) {
                        int bit = __builtin_ctzll(mask);
                        uint8_t b = static_cast<uint8_t>(word * 64 + bit);
                        uint64_t sym = (entry.prefix << 8U) | b;
                        uint64_t leaf_pos = (1ULL << wm.w) | sym;
                        leaves.push_back({sym, leaf_pos, entry.l, entry.r});
                        mask &= mask - 1;
                    }
                }
            }

            constexpr size_t PREFETCH_DIST = 16;
            const size_t n_leaves = leaves.size();
            for (size_t j = 0; j < n_leaves; ++j) {
                if constexpr (requires { allow.prefetch(wm.w, leaves[j + PREFETCH_DIST].leaf_pos); }) {
                    if (j + PREFETCH_DIST < n_leaves) {
                        allow.prefetch(wm.w, leaves[j + PREFETCH_DIST].leaf_pos);
                    }
                }
                if (allow(wm.w, leaves[j].leaf_pos)) {
                    callback(leaves[j].sym, leaves[j].l, leaves[j].r);
                }
            }
            break;
        }

        struct child_query {
            uint64_t l;
            uint64_t r;
            uint8_t b;
            uint64_t child_prefix;
            uint64_t child_bit_depth;
            uint64_t child_pos;
        };
        std::vector<child_query> candidate_children;

        for (const auto& entry : current_level) {
            uint64_t present[4];
            byte_level.index.collect_present_bytes(entry.l, entry.r, present);
            for (int word = 0; word < 4; ++word) {
                uint64_t mask = present[word];
                while (mask) {
                    int bit = __builtin_ctzll(mask);
                    uint8_t b = static_cast<uint8_t>(word * 64 + bit);
                    uint64_t child_prefix = (entry.prefix << 8U) | b;
                    uint64_t child_bit_depth = entry.bit_depth + 8;
                    uint64_t child_pos = (1ULL << child_bit_depth) | child_prefix;
                    candidate_children.push_back({entry.l, entry.r, b, child_prefix, child_bit_depth, child_pos});
                    mask &= mask - 1;
                }
            }
        }

        next_level.clear();
        constexpr size_t PREFETCH_DIST = 16;
        const size_t n_cands = candidate_children.size();
        std::vector<child_query> allowed_children;
        allowed_children.reserve(n_cands);
        for (size_t j = 0; j < n_cands; ++j) {
            if constexpr (requires { allow.prefetch(wm.w, candidate_children[j + PREFETCH_DIST].child_pos); }) {
                if (j + PREFETCH_DIST < n_cands) {
                    allow.prefetch(wm.w, candidate_children[j + PREFETCH_DIST].child_pos);
                }
            }
            if (allow(wm.w, candidate_children[j].child_pos)) {
                allowed_children.push_back(candidate_children[j]);
            }
        }

        size_t i = 0;
        while (i < allowed_children.size()) {
            const uint64_t l = allowed_children[i].l;
            const uint64_t r = allowed_children[i].r;
            size_t end = i + 1;
            while (end < allowed_children.size() && allowed_children[end].l == l && allowed_children[end].r == r) {
                ++end;
            }
            if (end - i >= 8) {
                alignas(32) uint32_t ranks_l[256], ranks_r[256];
                byte_level.index.rank_all_at(l, ranks_l);
                byte_level.index.rank_all_at(r + 1, ranks_r);
                for (size_t j = i; j < end; ++j) {
                    const uint8_t b = allowed_children[j].b;
                    const uint64_t rl = ranks_l[b];
                    const uint64_t rr = ranks_r[b];
                    if (rr > rl) {
                        next_level.push_back({byte_level.C[b] + rl,
                                              byte_level.C[b] + rr - 1,
                                              allowed_children[j].child_prefix,
                                              allowed_children[j].child_bit_depth});
                    }
                }
            } else {
                for (size_t j = i; j < end; ++j) {
                    auto [rl, rr] = byte_level.index.rank_pair(allowed_children[j].b, l, r + 1);
                    if (rr > rl) {
                        next_level.push_back({byte_level.C[allowed_children[j].b] + rl,
                                              byte_level.C[allowed_children[j].b] + rr - 1,
                                              allowed_children[j].child_prefix,
                                              allowed_children[j].child_bit_depth});
                    }
                }
            }
            i = end;
        }

        current_level = std::move(next_level);
    }
}

template <size_t B_SIZE, template <size_t, size_t> class ByteRank, class Allow, class Callback>
void visit_bwt_range(const cgd::ring::byte_bwt<B_SIZE, ByteRank>& bwt, uint64_t left, uint64_t right,
                     Allow&& allow, Callback&& callback) {
    if (left > right) return;
    const auto& wm = bwt.get_wm();
    if (wm.n == 0) return;
    if (!allow(wm.w, 1)) return;
    visit_byte_wm_level(wm, 0, left, right, 0, 0, allow, callback);
}

template <size_t B_SIZE, template <size_t, size_t> class ByteRank, class Allow, class Callback>
void visit_hybrid_wm_level(const cgd::ring::hybrid_wm<B_SIZE, ByteRank>& wm, int d, uint64_t l, uint64_t r,
                           uint64_t prefix, uint64_t bit_depth, Allow& allow, Callback& callback) {
    if (l > r) return;
    if (d == static_cast<int>(wm.total_levels)) {
        callback(prefix, l, r);
        return;
    }

    if (d < wm.r_bin) {
        uint64_t z_l = wm.bin_levels[d].rank0(l);
        uint64_t z_r = wm.bin_levels[d].rank0(r + 1);
        if (z_r > z_l) {
            uint64_t c0_prefix = (prefix << 1U);
            uint64_t c0_pos = (1ULL << (bit_depth + 1)) | c0_prefix;
            if (allow(wm.w, c0_pos)) {
                visit_hybrid_wm_level(wm, d + 1, z_l, z_r - 1, c0_prefix, bit_depth + 1, allow, callback);
            }
        }
        uint64_t o_l = l - z_l;
        uint64_t o_r = r + 1 - z_r;
        if (o_r > o_l) {
            uint64_t c1_prefix = (prefix << 1U) | 1U;
            uint64_t c1_pos = (1ULL << (bit_depth + 1)) | c1_prefix;
            if (allow(wm.w, c1_pos)) {
                visit_hybrid_wm_level(wm, d + 1, wm.bin_levels[d].zeros_count + o_l,
                                      wm.bin_levels[d].zeros_count + o_r - 1, c1_prefix, bit_depth + 1, allow, callback);
            }
        }
    } else {
        int l_byte = d - wm.r_bin;
        if (l == r) {
            uint64_t idx = l;
            uint64_t sym = prefix;
            uint64_t cur_depth = bit_depth;
            for (int ld = l_byte; ld < static_cast<int>(wm.byte_levels.size()); ++ld) {
                const uint8_t b = wm.byte_levels[ld].index.access(idx);
                sym = (sym << 8U) | b;
                cur_depth += 8;
                if (ld + 1 < static_cast<int>(wm.byte_levels.size())) {
                    if (!allow(wm.w, (1ULL << cur_depth) | sym)) {
                        return;
                    }
                    idx = wm.byte_levels[ld].C[b] + wm.byte_levels[ld].index.rank(b, idx);
                }
            }
            if (allow(wm.w, (1ULL << wm.w) | sym)) {
                callback(sym, idx, idx);
            }
            return;
        }
        uint64_t present[4];
        wm.byte_levels[l_byte].index.collect_present_bytes(l, r, present);

        if (d + 1 == static_cast<int>(wm.total_levels)) {
            struct leaf_cand {
                uint64_t sym;
                uint64_t leaf_pos;
            };
            std::array<leaf_cand, 256> cands;
            size_t n_cands = 0;
            for (int word = 0; word < 4; ++word) {
                uint64_t mask = present[word];
                while (mask) {
                    int bit = __builtin_ctzll(mask);
                    uint8_t b = static_cast<uint8_t>(word * 64 + bit);
                    uint64_t sym = (prefix << 8U) | b;
                    uint64_t leaf_pos = (1ULL << wm.w) | sym;
                    cands[n_cands++] = {sym, leaf_pos};
                    mask &= mask - 1;
                }
            }
            constexpr size_t PREFETCH_DIST = 8;
            for (size_t j = 0; j < n_cands; ++j) {
                if constexpr (requires { allow.prefetch(wm.w, cands[j + PREFETCH_DIST].leaf_pos); }) {
                    if (j + PREFETCH_DIST < n_cands) {
                        allow.prefetch(wm.w, cands[j + PREFETCH_DIST].leaf_pos);
                    }
                }
                if (allow(wm.w, cands[j].leaf_pos)) {
                    callback(cands[j].sym, l, r);
                }
            }
            return;
        }

        struct child_cand {
            uint8_t b;
            uint64_t child_prefix;
            uint64_t child_bit_depth;
            uint64_t child_pos;
        };
        std::array<child_cand, 256> cands;
        size_t n_cands = 0;
        for (int word = 0; word < 4; ++word) {
            uint64_t mask = present[word];
            while (mask) {
                int bit = __builtin_ctzll(mask);
                uint8_t b = static_cast<uint8_t>(word * 64 + bit);
                uint64_t child_prefix = (prefix << 8U) | b;
                uint64_t child_bit_depth = bit_depth + 8;
                uint64_t child_pos = (1ULL << child_bit_depth) | child_prefix;
                cands[n_cands++] = {b, child_prefix, child_bit_depth, child_pos};
                mask &= mask - 1;
            }
        }

        std::array<child_cand, 256> allowed_cands;
        size_t n_allowed = 0;
        constexpr size_t PREFETCH_DIST = 8;
        for (size_t j = 0; j < n_cands; ++j) {
            if constexpr (requires { allow.prefetch(wm.w, cands[j + PREFETCH_DIST].child_pos); }) {
                if (j + PREFETCH_DIST < n_cands) {
                    allow.prefetch(wm.w, cands[j + PREFETCH_DIST].child_pos);
                }
            }
            if (allow(wm.w, cands[j].child_pos)) {
                allowed_cands[n_allowed++] = cands[j];
            }
        }

        if (n_allowed >= 8) {
            alignas(32) uint32_t ranks_l[256], ranks_r[256];
            wm.byte_levels[l_byte].index.rank_all_at(l, ranks_l);
            wm.byte_levels[l_byte].index.rank_all_at(r + 1, ranks_r);
            for (size_t j = 0; j < n_allowed; ++j) {
                const uint8_t b = allowed_cands[j].b;
                const uint64_t rl = ranks_l[b];
                const uint64_t rr = ranks_r[b];
                if (rr > rl) {
                    visit_hybrid_wm_level(wm, d + 1, wm.byte_levels[l_byte].C[b] + rl,
                                          wm.byte_levels[l_byte].C[b] + rr - 1,
                                          allowed_cands[j].child_prefix, allowed_cands[j].child_bit_depth, allow, callback);
                }
            }
        } else {
            for (size_t j = 0; j < n_allowed; ++j) {
                auto [rl, rr] = wm.byte_levels[l_byte].index.rank_pair(allowed_cands[j].b, l, r + 1);
                if (rr > rl) {
                    visit_hybrid_wm_level(wm, d + 1, wm.byte_levels[l_byte].C[allowed_cands[j].b] + rl,
                                          wm.byte_levels[l_byte].C[allowed_cands[j].b] + rr - 1,
                                          allowed_cands[j].child_prefix, allowed_cands[j].child_bit_depth, allow, callback);
                }
            }
        }
    }
}

template <size_t B_SIZE, template <size_t, size_t> class ByteRank, class Allow, class Callback>
void visit_bwt_range(const cgd::ring::hybrid_bwt<B_SIZE, ByteRank>& bwt, uint64_t left, uint64_t right,
                     Allow&& allow, Callback&& callback) {
    if (left > right) return;
    const auto& wm = bwt.get_wm();
    if (wm.n == 0) return;
    if (!allow(wm.w, 1)) return;
    visit_hybrid_wm_level(wm, 0, left, right, 0, 0, allow, callback);
}

template <class Bwt, class Allow, class Callback>
void visit_bwt_range(const Bwt& bwt, uint64_t left, uint64_t right, Allow&& allow, Callback&& callback) {
    if (left > right) {
        return;
    }
    const auto& wavelet = bwt.get_wm();
    visit_wavelet_range(wavelet, wavelet.root(), sdsl::range_type{{left, right}}, 1, allow, callback);
}

template <class TargetAllow>
struct target_allow_adapter {
    TargetAllow target_allow;
    uint64_t states;

    inline bool operator()(uint32_t level, uint64_t position) const {
        return target_allow(level, position, states);
    }
    inline void prefetch(uint32_t level, uint64_t position) const {
        if constexpr (requires { target_allow.prefetch(level, position, states); }) {
            target_allow.prefetch(level, position, states);
        }
    }
};

template <class FirstBwt, class SecondBwt, class PredicateAllow, class TargetAllow, class Transition, class Emit>
void predicate_first_range(const FirstBwt& predicates, const SecondBwt& targets, uint64_t left, uint64_t right,
                           PredicateAllow&& predicate_allow, TargetAllow&& target_allow, Transition&& transition,
                           Emit&& emit) {
    if (left > right) {
        return;
    }
    auto visit_predicate = [&](uint64_t predicate, uint64_t rank_left, uint64_t rank_right) {
        const auto states = transition(predicate);
        if (states == 0) {
            return;
        }
        auto visit_target = [&](uint64_t target, uint64_t, uint64_t) { emit(target, states); };
        target_allow_adapter<TargetAllow&> allow_target{target_allow, states};
        if constexpr (is_multiary_bwt<FirstBwt>::value) {
            const auto [r_l, r_r] = predicates.backward_step(left, right, predicate);
            if (r_l <= r_r) {
                const auto target_base = targets.get_C(predicate);
                visit_bwt_range(targets, target_base + r_l, target_base + r_r, allow_target, visit_target);
            }
        } else {
            const auto target_base = targets.get_C(predicate);
            visit_bwt_range(targets, target_base + rank_left, target_base + rank_right, allow_target, visit_target);
        }
    };
    visit_bwt_range(predicates, left, right, predicate_allow, visit_predicate);
}


template <class Index> struct ring_wavelet_access;

template <class bwt_so_t, class bwt_p_t> struct ring_wavelet_access<cgd::ring::index<bwt_so_t, bwt_p_t>> {
    using index_type = cgd::ring::index<bwt_so_t, bwt_p_t>;

    template <class ActivePredicates, class TargetAllow, class Emit>
    static void selective_outgoing(const index_type& index, uint64_t subject,
                                   const ActivePredicates& active_predicates, TargetAllow&& target_allow, Emit&& emit) {
        if (subject == 0 || subject > index.max_s() || active_predicates.empty()) {
            return;
        }
        for (const auto& active : active_predicates) {
            if (active.predicate == 0 || active.predicate > index.max_p()) {
                continue;
            }
            const auto [left, right] = index.init_SP(subject, active.predicate);
            if (left <= right) {
                target_allow_adapter<TargetAllow&> allow_target{target_allow, active.states};
                auto visit_target = [&](uint64_t target, uint64_t, uint64_t) {
                    emit(target, active.states);
                };
                visit_bwt_range(index.o_spo(), left, right, allow_target, visit_target);
            }
        }
    }

    template <class ActivePredicates, class TargetAllow, class Emit>
    static void selective_incoming(const index_type& index, uint64_t object,
                                   const ActivePredicates& active_predicates, TargetAllow&& target_allow, Emit&& emit) {
        if (object == 0 || object > index.max_o() || active_predicates.empty()) {
            return;
        }
        const auto left = index.p_spo().get_C(object);
        const auto right = index.p_spo().get_C(object + 1) - 1;
        if (left > right) {
            return;
        }
        for (const auto& active : active_predicates) {
            if (active.predicate == 0 || active.predicate > index.max_p()) {
                continue;
            }
            const auto [rank_left, rank_right] = index.p_spo().backward_step(left, right, active.predicate);
            if (rank_left <= rank_right) {
                const auto target_base = index.s_spo().get_C(active.predicate);
                target_allow_adapter<TargetAllow&> allow_target{target_allow, active.states};
                auto visit_target = [&](uint64_t target, uint64_t, uint64_t) {
                    emit(target, active.states);
                };
                visit_bwt_range(index.s_spo(), target_base + rank_left, target_base + rank_right,
                                allow_target, visit_target);
            }
        }
    }

    static uint32_t predicate_level(const index_type& index) {
        if constexpr (requires { index.p_spo().get_wm().w; }) {
            return index.p_spo().get_wm().w;
        } else {
            return index.p_spo().get_wm().max_level;
        }
    }

    static uint64_t predicate_cardinality(const index_type& index, uint64_t predicate) {
        return index.s_spo().get_C(predicate + 1) - index.s_spo().get_C(predicate);
    }
};

template <class bwt_t> struct ring_wavelet_access<cgd::ring::unidirectional_index<bwt_t>> {
    using index_type = cgd::ring::unidirectional_index<bwt_t>;

    template <class ActivePredicates, class TargetAllow, class Emit>
    static void selective_outgoing(const index_type& index, uint64_t subject,
                                   const ActivePredicates& active_predicates, TargetAllow&& target_allow, Emit&& emit) {
        if (subject == 0 || subject > index.max_s() || active_predicates.empty()) {
            return;
        }
        const auto left = index.p_ops().get_C(subject);
        const auto right = index.p_ops().get_C(subject + 1) - 1;
        if (left > right) {
            return;
        }
        for (const auto& active : active_predicates) {
            if (active.predicate == 0 || active.predicate > index.max_p()) {
                continue;
            }
            const auto [rank_left, rank_right] = index.p_ops().backward_step(left, right, active.predicate);
            if (rank_left <= rank_right) {
                const auto target_base = index.o_ops().get_C(active.predicate);
                target_allow_adapter<TargetAllow&> allow_target{target_allow, active.states};
                auto visit_target = [&](uint64_t target, uint64_t, uint64_t) {
                    emit(target, active.states);
                };
                visit_bwt_range(index.o_ops(), target_base + rank_left, target_base + rank_right,
                                allow_target, visit_target);
            }
        }
    }

    template <class ActivePredicates, class TargetAllow, class Emit>
    static void selective_incoming(const index_type& index, uint64_t object,
                                   const ActivePredicates& active_predicates, TargetAllow&& target_allow, Emit&& emit) {
        if (object == 0 || object > index.max_o() || active_predicates.empty()) {
            return;
        }
        const auto left = index.p_spo().get_C(object);
        const auto right = index.p_spo().get_C(object + 1) - 1;
        if (left > right) {
            return;
        }
        for (const auto& active : active_predicates) {
            if (active.predicate == 0 || active.predicate > index.max_p()) {
                continue;
            }
            const auto [rank_left, rank_right] = index.p_spo().backward_step(left, right, active.predicate);
            if (rank_left <= rank_right) {
                const auto target_base = index.s_spo().get_C(active.predicate);
                target_allow_adapter<TargetAllow&> allow_target{target_allow, active.states};
                auto visit_target = [&](uint64_t target, uint64_t, uint64_t) {
                    emit(target, active.states);
                };
                visit_bwt_range(index.s_spo(), target_base + rank_left, target_base + rank_right,
                                allow_target, visit_target);
            }
        }
    }

    template <class PredicateAllow, class TargetAllow, class Transition, class Emit>
    static void incoming_nodes(const index_type& index, uint64_t first_object, uint64_t last_object,
                               PredicateAllow&& predicate_allow, TargetAllow&& target_allow, Transition&& transition,
                               Emit&& emit) {
        if (first_object > index.max_o()) {
            return;
        }
        last_object = std::min(last_object, index.max_o());
        predicate_first_range(index.p_spo(), index.s_spo(), index.p_spo().get_C(first_object),
                              index.p_spo().get_C(last_object + 1) - 1, std::forward<PredicateAllow>(predicate_allow),
                              std::forward<TargetAllow>(target_allow), std::forward<Transition>(transition),
                              std::forward<Emit>(emit));
    }

    template <class PredicateAllow, class TargetAllow, class Transition, class Emit>
    static void outgoing_nodes(const index_type& index, uint64_t first_subject, uint64_t last_subject,
                               PredicateAllow&& predicate_allow, TargetAllow&& target_allow, Transition&& transition,
                               Emit&& emit) {
        if (first_subject > index.max_s()) {
            return;
        }
        last_subject = std::min(last_subject, index.max_s());
        predicate_first_range(index.p_ops(), index.o_ops(), index.p_ops().get_C(first_subject),
                              index.p_ops().get_C(last_subject + 1) - 1, std::forward<PredicateAllow>(predicate_allow),
                              std::forward<TargetAllow>(target_allow), std::forward<Transition>(transition),
                              std::forward<Emit>(emit));
    }

    static uint32_t predicate_level(const index_type& index) {
        if constexpr (requires { index.p_spo().get_wm().w; }) {
            return index.p_spo().get_wm().w;
        } else {
            return index.p_spo().get_wm().max_level;
        }
    }

    static uint64_t predicate_cardinality(const index_type& index, uint64_t predicate) {
        return index.s_spo().get_C(predicate + 1) - index.s_spo().get_C(predicate);
    }
};

} // namespace detail
} // namespace cgd::rpq

#endif // CGD_RPQ_BACKENDS_RING_WAVELET_HPP
