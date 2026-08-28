#ifndef CGD_RPQ_NODEWISE_SESSION_HPP
#define CGD_RPQ_NODEWISE_SESSION_HPP

#include <cstddef>
#include <cstdint>
#include <deque>
#include <unordered_set>
#include <vector>

#include <absl/container/flat_hash_map.h>

#include <cgd/query/execution.hpp>
#include <cgd/rpq/detail/algorithm_nodewise.hpp>

namespace cgd::rpq {

// Resumable nodewise traversal for one bound RPQ endpoint. Work is suspended
// only between complete product-state expansions, so no adjacency position is
// lost when the caller asks for one result at a time.
template <class Index> class nodewise_session {
  public:
    using index_type = Index;
    using value_type = uint64_t;

  private:
    index_type* m_index;
    detail::index_view<index_type> m_view;
    const cgd::rpq::automaton* m_machine;
    detail::traversal_direction m_direction;
    value_type m_anchor;
    std::deque<detail::product_state> m_frontier;
    absl::flat_hash_map<value_type, uint64_t> m_seen;
    std::vector<value_type> m_results;
    std::unordered_set<value_type> m_result_set;
    std::size_t m_position = 0;
    bool m_complete = false;

    template <detail::traversal_direction Direction> bool accepts(uint64_t states) const {
        if constexpr (Direction == detail::traversal_direction::backward) {
            return m_machine->accepts_backward(states);
        } else {
            return m_machine->accepts_forward(states);
        }
    }

    template <detail::traversal_direction Direction> void enqueue(value_type node, uint64_t states) {
        if (states == 0) {
            return;
        }
        auto entry = m_seen.emplace(node, 0).first;
        const bool already_accepted = accepts<Direction>(entry->second);
        states &= ~entry->second;
        if (states == 0) {
            return;
        }
        entry->second |= states;
        if (!already_accepted && accepts<Direction>(entry->second) && m_result_set.insert(node).second) {
            m_results.push_back(node);
        }
        m_frontier.push_back(detail::product_state{node, states});
    }

    template <detail::traversal_direction Direction> void initialize() {
        const auto states = Direction == detail::traversal_direction::backward ? m_machine->final_states()
                                                                               : m_machine->initial_states();
        enqueue<Direction>(m_anchor, states);
    }

    template <detail::traversal_direction Direction> void expand_one() {
        const auto current = m_frontier.front();
        m_frontier.pop_front();
        auto enqueue_state = [&](value_type node, uint64_t states) {
            enqueue<Direction>(node, states);
            return true;
        };
        detail::expand_nodewise_direction<Direction, detail::predicate_direction::forward>(*m_index, m_view, *m_machine,
                                                                                           current, enqueue_state);
        detail::expand_nodewise_direction<Direction, detail::predicate_direction::inverse>(*m_index, m_view, *m_machine,
                                                                                           current, enqueue_state);
    }

    bool expand(cgd::query::execution_context& context) {
        if (m_complete || context.expired()) {
            return false;
        }
        if (m_frontier.empty()) {
            m_complete = true;
            return false;
        }
        if (m_direction == detail::traversal_direction::forward) {
            expand_one<detail::traversal_direction::forward>();
        } else {
            expand_one<detail::traversal_direction::backward>();
        }
        if (m_frontier.empty()) {
            m_complete = true;
        }
        return true;
    }

  public:
    nodewise_session(index_type& index, const cgd::rpq::automaton& machine, detail::traversal_direction direction,
                     value_type anchor)
        : m_index(&index), m_view(index), m_machine(&machine), m_direction(direction), m_anchor(anchor) {
        if (m_direction == detail::traversal_direction::forward) {
            initialize<detail::traversal_direction::forward>();
        } else {
            initialize<detail::traversal_direction::backward>();
        }
    }

    value_type next(cgd::query::execution_context& context) {
        while (m_position == m_results.size() && expand(context)) {
        }
        if (m_position == m_results.size()) {
            return 0;
        }
        return m_results[m_position++];
    }

    bool contains(value_type value, cgd::query::execution_context& context) {
        while (m_result_set.count(value) == 0 && expand(context)) {
        }
        return m_result_set.count(value) != 0;
    }

    bool has_any(cgd::query::execution_context& context) {
        while (m_results.empty() && expand(context)) {
        }
        return !m_results.empty();
    }

    bool complete() const {
        return m_complete;
    }

    void rewind() {
        m_position = 0;
    }
};

} // namespace cgd::rpq

#endif // CGD_RPQ_NODEWISE_SESSION_HPP
