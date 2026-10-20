#ifndef CGD_RPQ_DETAIL_SELECTIVE_RING_EXPAND_HPP
#define CGD_RPQ_DETAIL_SELECTIVE_RING_EXPAND_HPP

#include <cstddef>
#include <cstdint>

#include <cgd/rpq/automaton.hpp>
#include <cgd/rpq/backends/index.hpp>
#include <cgd/rpq/detail/algorithm_state.hpp>

namespace cgd::rpq::detail {

template <predicate_direction PredicateDirection>
const active_predicates_entry& selective_active_predicates(const automaton& machine, uint64_t states) {
    if constexpr (PredicateDirection == predicate_direction::forward) {
        return machine.active_predicates_forward(states);
    } else {
        return machine.active_predicates_backward_inverse(states);
    }
}

template <predicate_direction PredicateDirection, class Index, class Emit>
bool try_expand_selective_ring_outgoing(Index& index, const automaton& machine, uint64_t node, uint64_t states,
                                        Emit& emit) {
    const auto& active = selective_active_predicates<PredicateDirection>(machine, states);
    const auto active_count = active.size();
    if (active_count == 0) {
        return true;
    }

    if (!contains_subject(index, node)) {
        return true;
    }

    auto subject_interval = index.down_S(node);
    if (active_count > 1 && active_count >= subject_interval.size()) {
        return false;
    }

    for (std::size_t i = 0; i < active_count; ++i) {
        auto reusable_subject_interval = subject_interval;
        auto interval = index.down_S_P(reusable_subject_interval, node, active[i].predicate);
        if (interval.empty()) {
            continue;
        }
        for (auto target = index.min_O_in_SP(interval); target != 0;
             target = index.next_O_in_SP(interval, target + 1)) {
            emit(target, active[i].states);
        }
    }
    return true;
}

} // namespace cgd::rpq::detail

#endif // CGD_RPQ_DETAIL_SELECTIVE_RING_EXPAND_HPP
