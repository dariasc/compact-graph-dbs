#ifndef QUERY_RPQ_DETAIL_RPQ_ALGORITHM_WAVELET_HPP
#define QUERY_RPQ_DETAIL_RPQ_ALGORITHM_WAVELET_HPP

#include <algorithm>
#include <array>
#include <cstddef>
#include <deque>
#include <limits>

#include <query/rpq/detail/rpq_algorithm_common.hpp>
#include <query/rpq/detail/rpq_wavelet_frontier.hpp>
#include <query/rpq/rpq_wavelet_index.hpp>

namespace rpq {

template <class Index>
template <detail::predicate_direction PredicateDirection, class Transition, class Emit>
bool rpq_algorithm<Index>::try_expand_selective_ring_outgoing(uint64_t node, Transition& transition, Emit& emit) {
    constexpr bool inverse = PredicateDirection == detail::predicate_direction::inverse;
    using interval_type = decltype(m_index->down_S(node));
    struct active_predicate {
        uint64_t predicate = 0;
        uint64_t states = 0;
        interval_type interval;
    };
    std::array<active_predicate, std::numeric_limits<uint64_t>::digits> active_predicates;
    std::size_t active_count = 0;
    for (const auto& label : m_automaton.labels()) {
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

    if (!detail::contains_subject(*m_index, node)) {
        return true;
    }
    const auto subject_interval = m_index->down_S(node);
    const auto edge_count = subject_interval.size();
    if (active_count >= edge_count) {
        return false;
    }

    auto reusable_subject_interval = subject_interval;
    for (std::size_t i = 0; i < active_count; ++i) {
        active_predicates[i].interval =
            m_index->down_S_P(reusable_subject_interval, node, active_predicates[i].predicate);
    }

    for (std::size_t i = 0; i < active_count; ++i) {
        auto& interval = active_predicates[i].interval;
        if (interval.empty()) {
            continue;
        }
        for (auto target = m_index->min_O_in_SP(interval); target != 0;
             target = m_index->next_O_in_SP(interval, target + 1)) {
            emit(target, active_predicates[i].states);
        }
    }
    return true;
}

template <class Index>
template <class Frontier, detail::selective_ring_expansion RingExpansion, detail::traversal_direction Direction>
bool rpq_algorithm<Index>::evaluate_wavelet(uint64_t anchor, const rpq_term& target_constraint,
                                            const rpq_options& options, clock_type::time_point start,
                                            rpq_result& result, detail::wavelet_workspace& workspace) {
    constexpr bool backward = Direction == detail::traversal_direction::backward;
    workspace.reset();
    using state_type = typename Frontier::state_type;
    std::deque<state_type> frontier;
    const auto initial_states = backward ? m_automaton.final_states() : m_automaton.initial_states();
    frontier.push_back(Frontier::initial(anchor, initial_states));
    workspace.mark_seen(anchor, initial_states);

    if (accepts<Direction>(initial_states) &&
        !append_directional_result<Direction>(anchor, anchor, target_constraint, options, result)) {
        return false;
    }

    using access_type = detail::wavelet_index_access<index_type>;
    while (!frontier.empty()) {
        if (expired(start, options.timeout_seconds)) {
            result.completion = rpq_completion::timed_out;
            return false;
        }

        const auto current = frontier.front();
        frontier.pop_front();
        auto emit = [&](uint64_t node, uint64_t states) { workspace.merge_pending(node, states); };
        const auto candidate_states = backward ? 0 : m_automaton.forward_candidates(current.automaton_states);
        const auto query_states = backward ? current.automaton_states : candidate_states;

        auto outgoing_predicate_allowed = [&](uint32_t, uint64_t position) {
            return workspace.predicate_allowed(position, query_states, backward);
        };
        auto incoming_predicate_allowed = [&](uint32_t, uint64_t position) {
            return workspace.predicate_allowed(position, query_states, !backward);
        };
        auto target_allowed = [&](uint32_t level, uint64_t position, uint64_t states) {
            return workspace.target_allowed(level, position, states);
        };
        auto outgoing_transition = [&](uint64_t predicate) {
            return backward ? m_automaton.next_backward_graph(current.automaton_states, predicate, true)
                            : m_automaton.next_forward_graph(current.automaton_states, predicate, false);
        };
        auto incoming_transition = [&](uint64_t predicate) {
            return backward ? m_automaton.next_backward_graph(current.automaton_states, predicate, false)
                            : m_automaton.next_forward_graph(current.automaton_states, predicate, true);
        };

        if constexpr (Direction == detail::traversal_direction::backward) {
            Frontier::template incoming<access_type>(*m_index, current, incoming_predicate_allowed, target_allowed,
                                                     incoming_transition, emit);
        }

        bool outgoing_handled = false;
        if constexpr (RingExpansion == detail::selective_ring_expansion::enabled &&
                      access_type::outgoing_is_target_first) {
            constexpr auto predicate_direction =
                backward ? detail::predicate_direction::inverse : detail::predicate_direction::forward;
            outgoing_handled =
                try_expand_selective_ring_outgoing<predicate_direction>(current.node, outgoing_transition, emit);
        }
        if (!outgoing_handled) {
            Frontier::template outgoing<access_type>(*m_index, current, candidate_states, outgoing_predicate_allowed,
                                                     target_allowed, outgoing_transition, emit);
        }

        if constexpr (Direction == detail::traversal_direction::forward) {
            Frontier::template incoming<access_type>(*m_index, current, incoming_predicate_allowed, target_allowed,
                                                     incoming_transition, emit);
        }

        auto accept_result = [&](uint64_t node, uint64_t states, uint64_t previous_states) {
            if (accepts<Direction>(previous_states) || !accepts<Direction>(previous_states | states)) {
                return true;
            }
            return append_directional_result<Direction>(anchor, node, target_constraint, options, result);
        };
        if (!detail::flush_wavelet_frontier<Frontier>(frontier, workspace, accept_result)) {
            return false;
        }
    }
    return true;
}

template <class Index>
void rpq_algorithm<Index>::evaluate_wavelet_query(const rpq_term& left, const rpq_term& right,
                                                  const rpq_options& options, clock_type::time_point start,
                                                  bool repeated_variable, rpq_result& result) {
    using access_type = detail::wavelet_index_access<index_type>;
    using direction = detail::traversal_direction;
    using ring_expansion = detail::selective_ring_expansion;
    const auto max_node = std::max(m_index->max_s(), m_index->max_o());
    const auto node_upper_bound = m_index->n_triples() > std::numeric_limits<uint64_t>::max() / 2
                                      ? max_node
                                      : std::min(max_node, m_index->n_triples() * 2);
    auto workspace =
        detail::wavelet_workspace(access_type::predicate_level(*m_index), m_automaton, max_node, node_upper_bound);

    if (options.evaluation == rpq_evaluation::selective) {
        run_endpoint_traversal(
            left, right, repeated_variable,
            [&](uint64_t source, const rpq_term& target_constraint) {
                return evaluate_wavelet<detail::wavelet_node_frontier, ring_expansion::enabled, direction::forward>(
                    source, target_constraint, options, start, result, workspace);
            },
            [&](uint64_t target) {
                return evaluate_wavelet<detail::wavelet_node_frontier, ring_expansion::enabled, direction::backward>(
                    target, rpq_term::variable(), options, start, result, workspace);
            });
        return;
    }
    if constexpr (access_type::supports_node_batches) {
        if (options.evaluation == rpq_evaluation::batched) {
            run_endpoint_traversal(
                left, right, repeated_variable,
                [&](uint64_t source, const rpq_term& target_constraint) {
                    return evaluate_wavelet<detail::batched_wavelet_frontier, ring_expansion::disabled,
                                            direction::forward>(source, target_constraint, options, start, result,
                                                                workspace);
                },
                [&](uint64_t target) {
                    return evaluate_wavelet<detail::batched_wavelet_frontier, ring_expansion::disabled,
                                            direction::backward>(target, rpq_term::variable(), options, start, result,
                                                                 workspace);
                });
            return;
        }
    }
    throw std::logic_error("invalid wavelet RPQ evaluation mode");
}

} // namespace rpq

#endif // QUERY_RPQ_DETAIL_RPQ_ALGORITHM_WAVELET_HPP
