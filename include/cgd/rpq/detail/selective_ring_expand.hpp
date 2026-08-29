#ifndef CGD_RPQ_DETAIL_SELECTIVE_RING_EXPAND_HPP
#define CGD_RPQ_DETAIL_SELECTIVE_RING_EXPAND_HPP

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>

#include <cgd/rpq/automaton.hpp>
#include <cgd/rpq/backends/index.hpp>
#include <cgd/rpq/detail/algorithm_state.hpp>

namespace cgd::rpq::detail {

template <predicate_direction PredicateDirection, class Index, class Transition, class Emit>
bool try_expand_selective_ring_outgoing(Index& index, const automaton& machine, uint64_t node, Transition& transition,
                                        Emit& emit) {
    constexpr bool inverse = PredicateDirection == predicate_direction::inverse;
    using interval_type = decltype(index.down_S(node));
    struct active_predicate {
        uint64_t predicate = 0;
        uint64_t states = 0;
        interval_type interval;
    };
    std::array<active_predicate, std::numeric_limits<uint64_t>::digits> active_predicates;
    std::size_t active_count = 0;
    for (const auto& label : machine.labels()) {
        if (label.inverse != inverse) {
            continue;
        }
        const auto states = transition(label.graph_predicate);
        if (states != 0) {
            auto& active = active_predicates[active_count++];
            active.predicate = label.graph_predicate;
            active.states = states;
        }
    }
    if (active_count == 0) {
        return true;
    }

    if (!contains_subject(index, node)) {
        return true;
    }
    const auto subject_interval = index.down_S(node);
    const auto edge_count = subject_interval.size();
    if (active_count >= edge_count) {
        return false;
    }

    auto reusable_subject_interval = subject_interval;
    for (std::size_t i = 0; i < active_count; ++i) {
        active_predicates[i].interval = index.down_S_P(reusable_subject_interval, node, active_predicates[i].predicate);
    }

    for (std::size_t i = 0; i < active_count; ++i) {
        auto& interval = active_predicates[i].interval;
        if (interval.empty()) {
            continue;
        }
        for (auto target = index.min_O_in_SP(interval); target != 0;
             target = index.next_O_in_SP(interval, target + 1)) {
            emit(target, active_predicates[i].states);
        }
    }
    return true;
}

} // namespace cgd::rpq::detail

#endif // CGD_RPQ_DETAIL_SELECTIVE_RING_EXPAND_HPP
