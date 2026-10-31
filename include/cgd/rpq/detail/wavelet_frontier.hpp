#ifndef CGD_RPQ_DETAIL_WAVELET_FRONTIER_HPP
#define CGD_RPQ_DETAIL_WAVELET_FRONTIER_HPP

#include <cstddef>
#include <cstdint>
#include <deque>
#include <utility>

#include <absl/container/flat_hash_map.h>

#include <cgd/rpq/detail/algorithm_state.hpp>
#include <cgd/rpq/detail/wavelet_workspace.hpp>
#include <cgd/rpq/backends/index.hpp>

namespace cgd::rpq {
namespace detail {

class wavelet_node_queue {
  public:
    using state_type = product_state;

  private:
    std::deque<uint64_t> m_nodes;
    absl::flat_hash_map<uint64_t, uint64_t> m_pending;

  public:
    bool empty() const noexcept {
        return m_nodes.empty();
    }

    std::size_t size() const noexcept {
        return m_nodes.size();
    }

    state_type front() const {
        const auto node = m_nodes.front();
        const auto it = m_pending.find(node);
        return state_type{node, it != m_pending.end() ? it->second : 0ULL};
    }

    void pop_front() {
        const auto node = m_nodes.front();
        m_nodes.pop_front();
        m_pending.erase(node);
    }

    void push(uint64_t node, uint64_t states) {
        if (states == 0) {
            return;
        }
        auto entry = m_pending.try_emplace(node, states);
        if (!entry.second) {
            entry.first->second |= states;
        } else {
            m_nodes.push_back(node);
        }
    }

    void push_back(const state_type& item) {
        push(item.node, item.automaton_states);
    }

    void clear() {
        m_nodes.clear();
        m_pending.clear();
    }
};

struct wavelet_node_frontier {
    using state_type = product_state;
    using frontier_type = wavelet_node_queue;
    static constexpr bool uses_predicate_pruning = false;

    static state_type initial(uint64_t node, uint64_t states) {
        return state_type{node, states};
    }

    static void push(frontier_type& frontier, uint64_t node, uint64_t states) {
        frontier.push(node, states);
    }

    template <class Access, class Index, traversal_direction Direction, class TargetAllow, class Emit>
    static void expand(const Index& index, const automaton& machine, const state_type& current,
                       TargetAllow&& target_allow, Emit&& emit) {
        constexpr bool backward = Direction == traversal_direction::backward;
        const auto outgoing_active = backward ? machine.active_predicates_backward_inverse(current.automaton_states)
                                              : machine.active_predicates_forward(current.automaton_states);
        const auto incoming_active = backward ? machine.active_predicates_backward(current.automaton_states)
                                              : machine.active_predicates_forward_inverse(current.automaton_states);

        if (!outgoing_active.empty()) {
            Access::selective_outgoing(index, current.node, outgoing_active, target_allow, emit);
        }
        if (!incoming_active.empty()) {
            Access::selective_incoming(index, current.node, incoming_active, target_allow, emit);
        }
    }
};

struct batched_wavelet_frontier {
    using state_type = node_batch;
    using frontier_type = std::deque<state_type>;
    static constexpr bool uses_predicate_pruning = true;

    static state_type initial(uint64_t node, uint64_t states) {
        return state_type{node, node, states};
    }

    static void push(std::deque<state_type>& frontier, uint64_t node, uint64_t states) {
        if (!frontier.empty()) {
            auto& last = frontier.back();
            if (last.automaton_states == states && last.last_node + 1 == node) {
                last.last_node = node;
                return;
            }
        }
        frontier.push_back(state_type{node, node, states});
    }

    template <class Access, class Index, traversal_direction Direction, class Workspace, class TargetAllow, class Emit>
    static void expand(const Index& index, const automaton& machine, const state_type& current,
                       const Workspace& workspace, TargetAllow&& target_allow, Emit&& emit) {
        constexpr bool backward = Direction == traversal_direction::backward;
        const auto candidate_states = backward ? 0 : machine.forward_candidates(current.automaton_states);
        const auto query_states = backward ? current.automaton_states : candidate_states;

        auto outgoing_predicate_allowed = [&](uint32_t, uint64_t position) {
            return workspace.predicate_allowed(position, query_states, backward);
        };
        auto incoming_predicate_allowed = [&](uint32_t, uint64_t position) {
            return workspace.predicate_allowed(position, query_states, !backward);
        };
        auto outgoing_transition = [&](uint64_t predicate) {
            return backward ? machine.next_backward_graph(current.automaton_states, predicate, true)
                            : machine.next_forward_graph(current.automaton_states, predicate, false);
        };
        auto incoming_transition = [&](uint64_t predicate) {
            return backward ? machine.next_backward_graph(current.automaton_states, predicate, false)
                            : machine.next_forward_graph(current.automaton_states, predicate, true);
        };

        if constexpr (backward) {
            Access::incoming_nodes(index, current.first_node, current.last_node, incoming_predicate_allowed,
                                   target_allow, incoming_transition, emit);
            Access::outgoing_nodes(index, current.first_node, current.last_node, outgoing_predicate_allowed,
                                   target_allow, outgoing_transition, emit);
        } else {
            Access::outgoing_nodes(index, current.first_node, current.last_node, outgoing_predicate_allowed,
                                   target_allow, outgoing_transition, emit);
            Access::incoming_nodes(index, current.first_node, current.last_node, incoming_predicate_allowed,
                                   target_allow, incoming_transition, emit);
        }
    }
};

template <class Frontier, class AcceptResult>
bool flush_wavelet_frontier(typename Frontier::frontier_type& frontier, wavelet_workspace& workspace,
                            AcceptResult&& accept_result) {
    for (std::size_t position = 0; position < workspace.pending_nodes.size(); ++position) {
        const auto node = workspace.pending_nodes[position];
        const auto entry = workspace.pending.find(node);
        const auto previous_states = workspace.seen(node);
        const auto states = entry->second & ~previous_states;
        if (states == 0) {
            continue;
        }
        workspace.mark_seen(node, states);
        if (!accept_result(node, states, previous_states)) {
            workspace.pending.clear();
            workspace.pending_nodes.clear();
            return false;
        }
        Frontier::push(frontier, node, states);
    }
    workspace.pending.clear();
    workspace.pending_nodes.clear();
    return true;
}

} // namespace detail
} // namespace rpq

#endif // CGD_RPQ_DETAIL_WAVELET_FRONTIER_HPP
