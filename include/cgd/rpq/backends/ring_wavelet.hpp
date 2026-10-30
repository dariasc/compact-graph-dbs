#ifndef CGD_RPQ_BACKENDS_RING_WAVELET_HPP
#define CGD_RPQ_BACKENDS_RING_WAVELET_HPP

#include <algorithm>
#include <array>
#include <cstdint>
#include <utility>
#include <vector>

#include <cgd/ring/index.hpp>
#include <cgd/ring/unidirectional_index.hpp>
#include <cgd/core/filter.hpp>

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

template <class Bwt, class Allow, class Callback>
void visit_bwt_range(const Bwt& bwt, uint64_t left, uint64_t right, Allow&& allow, Callback&& callback) {
    if (left > right) {
        return;
    }
    const auto& wavelet = bwt.get_wm();
    visit_wavelet_range(wavelet, wavelet.root(), sdsl::range_type{{left, right}}, 1, allow, callback);
}

template <class FirstBwt, class SecondBwt, class PredicateAllow, class TargetAllow, class Transition, class Emit>
void predicate_first_range(const FirstBwt& predicates, const SecondBwt& targets, uint64_t left, uint64_t right,
                           PredicateAllow&& predicate_allow, TargetAllow&& target_allow, Transition&& transition,
                           Emit&& emit) {
    auto visit_predicate = [&](uint64_t predicate, uint64_t rank_left, uint64_t rank_right) {
        const auto states = transition(predicate);
        if (states == 0) {
            return;
        }
        auto visit_target = [&](uint64_t target, uint64_t, uint64_t) { emit(target, states); };
        auto allow_target = [&](uint32_t level, uint64_t position) { return target_allow(level, position, states); };
        const auto target_base = targets.get_C(predicate);
        visit_bwt_range(targets, target_base + rank_left, target_base + rank_right, allow_target, visit_target);
    };
    visit_bwt_range(predicates, left, right, predicate_allow, visit_predicate);
}


template <class Index> struct ring_wavelet_access;

template <class bwt_so_t, class bwt_p_t> struct ring_wavelet_access<cgd::ring::index<bwt_so_t, bwt_p_t>> {
    using index_type = cgd::ring::index<bwt_so_t, bwt_p_t>;

    template <class ActualIndex = index_type, class ActivePredicates, class TargetAllow, class Emit>
    static void selective_outgoing(const ActualIndex& index, uint64_t subject,
                                   const ActivePredicates& active_predicates, TargetAllow&& target_allow, Emit&& emit) {
        if (subject == 0 || subject > index.max_s() || active_predicates.empty()) {
            return;
        }
        for (const auto& active : active_predicates) {
            if (active.predicate == 0 || active.predicate > index.max_p()) {
                continue;
            }
            if constexpr (has_sp_filter_v<ActualIndex>) {
                if (!index.filter_sp().contains2(subject, active.predicate)) {
                    continue;
                }
            }
            const auto [left, right] = index.init_SP(subject, active.predicate);
            if (left <= right) {
                auto allow_target = [&](uint32_t level, uint64_t position) {
                    return target_allow(level, position, active.states);
                };
                auto visit_target = [&](uint64_t target, uint64_t, uint64_t) {
                    emit(target, active.states);
                };
                visit_bwt_range(index.o_spo(), left, right, allow_target, visit_target);
            }
        }
    }

    template <class ActualIndex = index_type, class ActivePredicates, class TargetAllow, class Emit>
    static void selective_incoming(const ActualIndex& index, uint64_t object,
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
            if constexpr (has_po_filter_v<ActualIndex>) {
                if (!index.filter_po().contains2(active.predicate, object)) {
                    continue;
                }
            }
            const auto [rank_left, rank_right] = index.p_spo().backward_step(left, right, active.predicate);
            if (rank_left <= rank_right) {
                const auto target_base = index.s_spo().get_C(active.predicate);
                auto allow_target = [&](uint32_t level, uint64_t position) {
                    return target_allow(level, position, active.states);
                };
                auto visit_target = [&](uint64_t target, uint64_t, uint64_t) {
                    emit(target, active.states);
                };
                visit_bwt_range(index.s_spo(), target_base + rank_left, target_base + rank_right,
                                allow_target, visit_target);
            }
        }
    }

    static uint32_t predicate_level(const index_type& index) {
        return index.p_spo().get_wm().max_level;
    }

    static uint64_t predicate_cardinality(const index_type& index, uint64_t predicate) {
        return index.s_spo().get_C(predicate + 1) - index.s_spo().get_C(predicate);
    }
};

template <class bwt_t> struct ring_wavelet_access<cgd::ring::unidirectional_index<bwt_t>> {
    using index_type = cgd::ring::unidirectional_index<bwt_t>;

    template <class ActualIndex = index_type, class ActivePredicates, class TargetAllow, class Emit>
    static void selective_outgoing(const ActualIndex& index, uint64_t subject,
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
            if constexpr (has_sp_filter_v<ActualIndex>) {
                if (!index.filter_sp().contains2(subject, active.predicate)) {
                    continue;
                }
            }
            const auto [rank_left, rank_right] = index.p_ops().backward_step(left, right, active.predicate);
            if (rank_left <= rank_right) {
                const auto target_base = index.o_ops().get_C(active.predicate);
                auto allow_target = [&](uint32_t level, uint64_t position) {
                    return target_allow(level, position, active.states);
                };
                auto visit_target = [&](uint64_t target, uint64_t, uint64_t) {
                    emit(target, active.states);
                };
                visit_bwt_range(index.o_ops(), target_base + rank_left, target_base + rank_right,
                                allow_target, visit_target);
            }
        }
    }

    template <class ActualIndex = index_type, class ActivePredicates, class TargetAllow, class Emit>
    static void selective_incoming(const ActualIndex& index, uint64_t object,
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
            if constexpr (has_po_filter_v<ActualIndex>) {
                if (!index.filter_po().contains2(active.predicate, object)) {
                    continue;
                }
            }
            const auto [rank_left, rank_right] = index.p_spo().backward_step(left, right, active.predicate);
            if (rank_left <= rank_right) {
                const auto target_base = index.s_spo().get_C(active.predicate);
                auto allow_target = [&](uint32_t level, uint64_t position) {
                    return target_allow(level, position, active.states);
                };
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
        return index.p_spo().get_wm().max_level;
    }

    static uint64_t predicate_cardinality(const index_type& index, uint64_t predicate) {
        return index.s_spo().get_C(predicate + 1) - index.s_spo().get_C(predicate);
    }
};

template <class Index, class Config>
struct ring_wavelet_access<cgd::filtered_index<Index, Config>> {
    using index_type = cgd::filtered_index<Index, Config>;

    template <class ActivePredicates, class TargetAllow, class Emit>
    static void selective_outgoing(const index_type& index, uint64_t subject,
                                   const ActivePredicates& active_predicates, TargetAllow&& target_allow, Emit&& emit) {
        ring_wavelet_access<Index>::selective_outgoing(index, subject, active_predicates,
                                                      std::forward<TargetAllow>(target_allow), std::forward<Emit>(emit));
    }

    template <class ActivePredicates, class TargetAllow, class Emit>
    static void selective_incoming(const index_type& index, uint64_t object,
                                   const ActivePredicates& active_predicates, TargetAllow&& target_allow, Emit&& emit) {
        ring_wavelet_access<Index>::selective_incoming(index, object, active_predicates,
                                                      std::forward<TargetAllow>(target_allow), std::forward<Emit>(emit));
    }

    template <class PredicateAllow, class TargetAllow, class Transition, class Emit>
    static void incoming_nodes(const index_type& index, uint64_t first_object, uint64_t last_object,
                               PredicateAllow&& predicate_allow, TargetAllow&& target_allow, Transition&& transition,
                               Emit&& emit) {
        ring_wavelet_access<Index>::incoming_nodes(index, first_object, last_object,
                                                   std::forward<PredicateAllow>(predicate_allow),
                                                   std::forward<TargetAllow>(target_allow),
                                                   std::forward<Transition>(transition), std::forward<Emit>(emit));
    }

    template <class PredicateAllow, class TargetAllow, class Transition, class Emit>
    static void outgoing_nodes(const index_type& index, uint64_t first_subject, uint64_t last_subject,
                               PredicateAllow&& predicate_allow, TargetAllow&& target_allow, Transition&& transition,
                               Emit&& emit) {
        ring_wavelet_access<Index>::outgoing_nodes(index, first_subject, last_subject,
                                                   std::forward<PredicateAllow>(predicate_allow),
                                                   std::forward<TargetAllow>(target_allow),
                                                   std::forward<Transition>(transition), std::forward<Emit>(emit));
    }

    static uint32_t predicate_level(const index_type& index) {
        return ring_wavelet_access<Index>::predicate_level(index);
    }

    static uint64_t predicate_cardinality(const index_type& index, uint64_t predicate) {
        return ring_wavelet_access<Index>::predicate_cardinality(index, predicate);
    }
};

} // namespace detail
} // namespace cgd::rpq

#endif // CGD_RPQ_BACKENDS_RING_WAVELET_HPP
