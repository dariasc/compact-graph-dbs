#ifndef QUERY_RPQ_DETAIL_RPQ_WAVELET_FRONTIER_HPP
#define QUERY_RPQ_DETAIL_RPQ_WAVELET_FRONTIER_HPP

#include <cstddef>
#include <cstdint>
#include <deque>
#include <utility>

#include <query/rpq/detail/rpq_algorithm_state.hpp>
#include <query/rpq/detail/rpq_wavelet_workspace.hpp>
#include <query/rpq/rpq_index_view.hpp>

namespace rpq {
namespace detail {

struct wavelet_node_frontier {
    using state_type = product_state;

    static state_type initial(uint64_t node, uint64_t states) {
        return state_type{node, states};
    }

    static void push(std::deque<state_type>& frontier, uint64_t node, uint64_t states) {
        frontier.push_back(state_type{node, states});
    }

    template <class Access, class Index, class PredicateAllow, class TargetAllow, class Transition, class Emit>
    static void outgoing(const Index& index, const state_type& current, uint64_t target_states_upper_bound,
                         PredicateAllow&& predicate_allow, TargetAllow&& target_allow, Transition&& transition,
                         Emit&& emit) {
        if (!detail::contains_subject(index, current.node)) {
            return;
        }
        Access::outgoing(index, current.node, target_states_upper_bound, std::forward<PredicateAllow>(predicate_allow),
                         std::forward<TargetAllow>(target_allow), std::forward<Transition>(transition),
                         std::forward<Emit>(emit));
    }

    template <class Access, class Index, class PredicateAllow, class TargetAllow, class Transition, class Emit>
    static void incoming(const Index& index, const state_type& current, PredicateAllow&& predicate_allow,
                         TargetAllow&& target_allow, Transition&& transition, Emit&& emit) {
        if (!detail::contains_object(index, current.node)) {
            return;
        }
        Access::incoming(index, current.node, std::forward<PredicateAllow>(predicate_allow),
                         std::forward<TargetAllow>(target_allow), std::forward<Transition>(transition),
                         std::forward<Emit>(emit));
    }
};

struct batched_wavelet_frontier {
    using state_type = node_batch;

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

    template <class Access, class Index, class PredicateAllow, class TargetAllow, class Transition, class Emit>
    static void outgoing(const Index& index, const state_type& current, uint64_t, PredicateAllow&& predicate_allow,
                         TargetAllow&& target_allow, Transition&& transition, Emit&& emit) {
        Access::outgoing_nodes(index, current.first_node, current.last_node,
                               std::forward<PredicateAllow>(predicate_allow), std::forward<TargetAllow>(target_allow),
                               std::forward<Transition>(transition), std::forward<Emit>(emit));
    }

    template <class Access, class Index, class PredicateAllow, class TargetAllow, class Transition, class Emit>
    static void incoming(const Index& index, const state_type& current, PredicateAllow&& predicate_allow,
                         TargetAllow&& target_allow, Transition&& transition, Emit&& emit) {
        Access::incoming_nodes(index, current.first_node, current.last_node,
                               std::forward<PredicateAllow>(predicate_allow), std::forward<TargetAllow>(target_allow),
                               std::forward<Transition>(transition), std::forward<Emit>(emit));
    }
};

template <class Frontier, class AcceptResult>
bool flush_wavelet_frontier(std::deque<typename Frontier::state_type>& frontier, wavelet_workspace& workspace,
                            AcceptResult&& accept_result) {
    for (std::size_t position = 0; position < workspace.pending_nodes.size(); ++position) {
        const auto node = workspace.pending_nodes[position];
        const auto entry = workspace.pending.find(node);
        const auto previous_states = workspace.seen(node);
        const auto states = entry->second & ~previous_states;
        workspace.pending.erase(entry);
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
    workspace.pending_nodes.clear();
    return true;
}

} // namespace detail
} // namespace rpq

#endif // QUERY_RPQ_DETAIL_RPQ_WAVELET_FRONTIER_HPP
