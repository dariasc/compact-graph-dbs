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
#include <cgd/rpq/detail/session_results.hpp>
#include <cgd/rpq/detail/wavelet_frontier.hpp>

namespace cgd::rpq::detail {

template <class Index, class Frontier> class wavelet_session {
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
        return wavelet_workspace(access_type::predicate_level(index), machine, max_node, node_upper_bound,
                                 Frontier::uses_predicate_pruning);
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
        const auto current = m_frontier.front();
        m_frontier.pop_front();
        auto emit = [&](uint64_t node, uint64_t states) { m_workspace.merge_pending(node, states); };
        struct target_allow_checker {
            wavelet_workspace* workspace;
            inline bool operator()(uint32_t level, uint64_t position, uint64_t states) const {
                return workspace->target_allowed(level, position, states);
            }
            inline void prefetch(uint32_t level, uint64_t position, uint64_t = 0) const {
                workspace->prefetch_target(level, position);
            }
        } target_allowed{&m_workspace};

        if constexpr (Frontier::uses_predicate_pruning) {
            Frontier::template expand<access_type, index_type, Direction>(
                *m_index, *m_machine, current, m_workspace, target_allowed, emit);
        } else {
            Frontier::template expand<access_type, index_type, Direction>(
                *m_index, *m_machine, current, target_allowed, emit);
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

    bool probe_step(cgd::query::execution_context& context) {
        return expand(context);
    }

    bool peek_accepted(value_type value) const {
        return accepted(value);
    }

    std::size_t frontier_size() const {
        return m_frontier.size();
    }

    bool complete() const {
        return m_results.complete();
    }

    std::size_t size() const {
        return m_results.size();
    }

    void rewind() {
        m_results.rewind();
    }
};

} // namespace cgd::rpq::detail

#endif // CGD_RPQ_DETAIL_WAVELET_SESSION_HPP
