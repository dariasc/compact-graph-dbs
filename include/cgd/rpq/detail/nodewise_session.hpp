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

  private:
    index_type* m_index;
    index_view<index_type> m_view;
    const cgd::rpq::automaton* m_machine;
    traversal_direction m_direction;
    std::deque<product_state> m_frontier;
    absl::flat_hash_map<value_type, uint64_t> m_seen;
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
        return entry != m_seen.end() && accepts<Direction>(entry->second);
    }

    bool accepted(value_type node) const {
        return m_direction == traversal_direction::forward ? accepted<traversal_direction::forward>(node)
                                                           : accepted<traversal_direction::backward>(node);
    }

    template <traversal_direction Direction> void enqueue(value_type node, uint64_t states) {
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
        if (!already_accepted && accepts<Direction>(entry->second)) {
            m_results.add(node);
        }
        m_frontier.push_back(product_state{node, states});
    }

    template <traversal_direction Direction> void initialize(value_type anchor) {
        const auto states =
            Direction == traversal_direction::backward ? m_machine->final_states() : m_machine->initial_states();
        enqueue<Direction>(anchor, states);
    }

    template <traversal_direction Direction> void expand_one() {
        const auto current = m_frontier.front();
        m_frontier.pop_front();
        auto enqueue_state = [&](value_type node, uint64_t states) {
            enqueue<Direction>(node, states);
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

#endif // CGD_RPQ_DETAIL_NODEWISE_SESSION_HPP
