#ifndef CGD_RPQ_DETAIL_WAVELET_SESSION_HPP
#define CGD_RPQ_DETAIL_WAVELET_SESSION_HPP

#include <algorithm>
#include <cstdint>
#include <deque>
#include <limits>

#include <cgd/query/execution.hpp>
#include <cgd/rpq/automaton.hpp>
#include <cgd/rpq/backends/ring_wavelet.hpp>
#include <cgd/rpq/detail/algorithm_state.hpp>
#include <cgd/rpq/detail/selective_ring_expand.hpp>
#include <cgd/rpq/detail/session_results.hpp>
#include <cgd/rpq/detail/wavelet_frontier.hpp>

namespace cgd::rpq::detail {

template <class Index, class Frontier, selective_ring_expansion RingExpansion> class wavelet_session {
  public:
    using index_type = Index;
    using value_type = uint64_t;
    using access_type = ring_wavelet_access<index_type>;
    using frontier_type = std::deque<typename Frontier::state_type>;

  private:
    index_type* m_index;
    const automaton* m_machine;
    traversal_direction m_direction;
    wavelet_workspace m_workspace;
    frontier_type m_frontier;
    session_results m_results;

    static wavelet_workspace make_workspace(index_type& index, const automaton& machine) {
        const auto max_node = std::max(index.max_s(), index.max_o());
        const auto node_upper_bound = index.n_triples() > std::numeric_limits<uint64_t>::max() / 2
                                          ? max_node
                                          : std::min(max_node, index.n_triples() * 2);
        return wavelet_workspace(access_type::predicate_level(index), machine, max_node, node_upper_bound);
    }

    template <traversal_direction Direction> bool accepts(uint64_t states) const {
        if constexpr (Direction == traversal_direction::backward) {
            return m_machine->accepts_backward(states);
        } else {
            return m_machine->accepts_forward(states);
        }
    }

    template <traversal_direction Direction> bool accepted(value_type node) const {
        return accepts<Direction>(m_workspace.seen(node));
    }

    bool accepted(value_type node) const {
        return m_direction == traversal_direction::forward ? accepted<traversal_direction::forward>(node)
                                                           : accepted<traversal_direction::backward>(node);
    }

    template <traversal_direction Direction> void initialize(value_type anchor) {
        const auto states =
            Direction == traversal_direction::backward ? m_machine->final_states() : m_machine->initial_states();
        m_frontier.push_back(Frontier::initial(anchor, states));
        m_workspace.mark_seen(anchor, states);
        if (accepts<Direction>(states)) {
            m_results.add(anchor);
        }
    }

    template <traversal_direction Direction> void expand_one() {
        constexpr bool backward = Direction == traversal_direction::backward;
        const auto current = m_frontier.front();
        m_frontier.pop_front();
        auto emit = [&](uint64_t node, uint64_t states) { m_workspace.merge_pending(node, states); };
        const auto candidate_states = backward ? 0 : m_machine->forward_candidates(current.automaton_states);
        const auto query_states = backward ? current.automaton_states : candidate_states;

        auto outgoing_predicate_allowed = [&](uint32_t, uint64_t position) {
            return m_workspace.predicate_allowed(position, query_states, backward);
        };
        auto incoming_predicate_allowed = [&](uint32_t, uint64_t position) {
            return m_workspace.predicate_allowed(position, query_states, !backward);
        };
        auto target_allowed = [&](uint32_t level, uint64_t position, uint64_t states) {
            return m_workspace.target_allowed(level, position, states);
        };
        auto outgoing_transition = [&](uint64_t predicate) {
            return backward ? m_machine->next_backward_graph(current.automaton_states, predicate, true)
                            : m_machine->next_forward_graph(current.automaton_states, predicate, false);
        };
        auto incoming_transition = [&](uint64_t predicate) {
            return backward ? m_machine->next_backward_graph(current.automaton_states, predicate, false)
                            : m_machine->next_forward_graph(current.automaton_states, predicate, true);
        };

        if constexpr (Direction == traversal_direction::backward) {
            Frontier::template incoming<access_type>(*m_index, current, incoming_predicate_allowed, target_allowed,
                                                     incoming_transition, emit);
        }

        bool outgoing_handled = false;
        if constexpr (RingExpansion == selective_ring_expansion::enabled && access_type::outgoing_is_target_first) {
            constexpr auto predicate_direction =
                backward ? detail::predicate_direction::inverse : detail::predicate_direction::forward;
            outgoing_handled = detail::try_expand_selective_ring_outgoing<predicate_direction>(
                *m_index, *m_machine, current.node, current.automaton_states, emit);
        }
        if (!outgoing_handled) {
            Frontier::template outgoing<access_type>(*m_index, current, candidate_states, outgoing_predicate_allowed,
                                                     target_allowed, outgoing_transition, emit);
        }

        if constexpr (Direction == traversal_direction::forward) {
            Frontier::template incoming<access_type>(*m_index, current, incoming_predicate_allowed, target_allowed,
                                                     incoming_transition, emit);
        }

        auto accept_result = [&](uint64_t node, uint64_t states, uint64_t previous_states) {
            if (!accepts<Direction>(previous_states) && accepts<Direction>(previous_states | states)) {
                m_results.add(node);
            }
            return true;
        };
        detail::flush_wavelet_frontier<Frontier>(m_frontier, m_workspace, accept_result);
    }

    bool expand(cgd::query::execution_context& context) {
        if (m_results.complete() || context.expired()) {
            return false;
        }
        if (m_frontier.empty()) {
            m_results.mark_complete();
            return false;
        }
        if (m_direction == traversal_direction::forward) {
            expand_one<traversal_direction::forward>();
        } else {
            expand_one<traversal_direction::backward>();
        }
        if (m_frontier.empty()) {
            m_results.mark_complete();
        }
        return true;
    }

  public:
    wavelet_session(index_type& index, const automaton& machine, traversal_direction direction, value_type anchor)
        : m_index(&index), m_machine(&machine), m_direction(direction), m_workspace(make_workspace(index, machine)) {
        if (m_direction == traversal_direction::forward) {
            initialize<traversal_direction::forward>(anchor);
        } else {
            initialize<traversal_direction::backward>(anchor);
        }
    }

    value_type next(cgd::query::execution_context& context) {
        return m_results.next(context, [this](auto& current_context) { return expand(current_context); });
    }

    bool contains(value_type value, cgd::query::execution_context& context) {
        return m_results.contains(
            value, context, [this](value_type candidate) { return accepted(candidate); },
            [this](auto& current_context) { return expand(current_context); });
    }

    bool has_any(cgd::query::execution_context& context) {
        return m_results.has_any(context, [this](auto& current_context) { return expand(current_context); });
    }

    bool complete() const {
        return m_results.complete();
    }

    void rewind() {
        m_results.rewind();
    }
};

} // namespace cgd::rpq::detail

#endif // CGD_RPQ_DETAIL_WAVELET_SESSION_HPP
