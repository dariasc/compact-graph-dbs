#ifndef CGD_RPQ_DETAIL_NODEWISE_SESSION_HPP
#define CGD_RPQ_DETAIL_NODEWISE_SESSION_HPP

#include <cstdint>
#include <deque>

#include <absl/container/flat_hash_map.h>

#include <cgd/query/execution.hpp>
#include <cgd/rpq/detail/algorithm_nodewise.hpp>
#include <cgd/rpq/detail/session_results.hpp>

namespace cgd::rpq::detail {

// Resumable nodewise traversal for one bound RPQ endpoint. Work is suspended
// only between complete product-state expansions, so no adjacency position is
// lost when the caller asks for one result at a time.
template <class Index> class nodewise_session {
  public:
    using index_type = Index;
    using value_type = uint64_t;

    struct node_state {
        uint64_t processed = 0;
        uint64_t pending = 0;
        bool in_queue = false;
    };

  private:
    index_type* m_index;
    index_view<index_type> m_view;
    const cgd::rpq::automaton* m_machine;
    traversal_direction m_direction;
    std::deque<value_type> m_frontier;
    absl::flat_hash_map<value_type, node_state> m_seen;
    session_results m_results;

    template <traversal_direction Direction> bool accepts(uint64_t states) const {
        if constexpr (Direction == traversal_direction::backward) {
            return m_machine->accepts_backward(states);
        } else {
            return m_machine->accepts_forward(states);
        }
    }

    template <traversal_direction Direction> bool accepted(value_type node) const {
        const auto entry = m_seen.find(node);
        return entry != m_seen.end() && accepts<Direction>(entry->second.processed | entry->second.pending);
    }

    bool accepted(value_type node) const {
        return m_direction == traversal_direction::forward ? accepted<traversal_direction::forward>(node)
                                                           : accepted<traversal_direction::backward>(node);
    }

    template <traversal_direction Direction> void enqueue(value_type node, uint64_t states) {
        if (states == 0) {
            return;
        }
        auto& entry = m_seen[node];
        const uint64_t current_all = entry.processed | entry.pending;
        const bool already_accepted = accepts<Direction>(current_all);
        const uint64_t new_states = states & ~current_all;
        if (new_states == 0) {
            return;
        }
        if (!already_accepted && accepts<Direction>(current_all | new_states)) {
            m_results.add(node);
        }
        entry.pending |= new_states;
        if (!entry.in_queue) {
            entry.in_queue = true;
            m_frontier.push_back(node);
        }
    }

    template <traversal_direction Direction> void initialize(value_type anchor) {
        const auto states =
            Direction == traversal_direction::backward ? m_machine->final_states() : m_machine->initial_states();
        enqueue<Direction>(anchor, states);
    }

    template <traversal_direction Direction> void expand_one() {
        const auto node = m_frontier.front();
        m_frontier.pop_front();
        auto& entry = m_seen[node];
        entry.in_queue = false;
        const auto states_to_expand = entry.pending;
        entry.processed |= states_to_expand;
        entry.pending = 0;

        const product_state current{node, states_to_expand};
        auto enqueue_state = [&](value_type target, uint64_t states) {
            enqueue<Direction>(target, states);
            return true;
        };
        expand_nodewise_direction<Direction, predicate_direction::forward>(*m_index, m_view, *m_machine, current,
                                                                           enqueue_state);
        expand_nodewise_direction<Direction, predicate_direction::inverse>(*m_index, m_view, *m_machine, current,
                                                                           enqueue_state);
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
    nodewise_session(index_type& index, const cgd::rpq::automaton& machine, traversal_direction direction,
                     value_type anchor)
        : m_index(&index), m_view(index), m_machine(&machine), m_direction(direction) {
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

#endif // CGD_RPQ_DETAIL_NODEWISE_SESSION_HPP
