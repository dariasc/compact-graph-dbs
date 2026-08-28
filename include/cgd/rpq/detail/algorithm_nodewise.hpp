#ifndef CGD_RPQ_DETAIL_ALGORITHM_NODEWISE_HPP
#define CGD_RPQ_DETAIL_ALGORITHM_NODEWISE_HPP

#include <array>
#include <deque>
#include <limits>

#include <absl/container/flat_hash_map.h>

#include <cgd/rpq/detail/algorithm_common.hpp>
#include <cgd/rpq/backends/ring_wavelet.hpp>

namespace cgd::rpq {

namespace detail {

struct active_predicate {
    uint64_t predicate = 0;
    uint64_t states = 0;
};

struct nodewise_workspace {
    std::deque<product_state> frontier;
    absl::flat_hash_map<uint64_t, uint64_t> seen;
    bool target_found = false;
};

template <edge_direction Direction, class Index>
uint64_t nodewise_degree_up_to(Index& index, uint64_t node, uint64_t limit) {
    if constexpr (Direction == edge_direction::incoming) {
        return incoming_degree_up_to(index, node, limit);
    } else {
        return outgoing_degree_up_to(index, node, limit);
    }
}

template <edge_direction Direction, class View, class Callback>
bool for_each_nodewise_edge(View& view, uint64_t node, Callback&& callback) {
    if constexpr (Direction == edge_direction::incoming) {
        return view.for_each_incoming(node, std::forward<Callback>(callback));
    } else {
        return view.for_each_outgoing(node, std::forward<Callback>(callback));
    }
}

template <edge_direction Direction, class View, class Callback>
bool for_each_nodewise_neighbor(View& view, uint64_t node, uint64_t predicate, Callback&& callback) {
    if constexpr (Direction == edge_direction::incoming) {
        return view.for_each_incoming(node, predicate, std::forward<Callback>(callback));
    } else {
        return view.for_each_outgoing(node, predicate, std::forward<Callback>(callback));
    }
}

template <edge_direction Direction, class View, class Predicates, class Callback>
bool for_each_matching_nodewise_neighbor(View& view, uint64_t node, const Predicates& predicates, std::size_t count,
                                         Callback&& callback) {
    if constexpr (Direction == edge_direction::incoming) {
        return view.for_each_matching_incoming(node, predicates, count, std::forward<Callback>(callback));
    } else {
        return view.for_each_matching_outgoing(node, predicates, count, std::forward<Callback>(callback));
    }
}

template <traversal_direction Direction, predicate_direction PredicateDirection>
uint64_t nodewise_transition(const automaton& machine, const product_state& current, uint64_t predicate) {
    constexpr bool inverse = PredicateDirection == predicate_direction::inverse;
    if constexpr (Direction == traversal_direction::backward) {
        return machine.next_backward_graph(current.automaton_states, predicate, inverse);
    } else {
        return machine.next_forward_graph(current.automaton_states, predicate, inverse);
    }
}

template <traversal_direction Direction, predicate_direction PredicateDirection, class View, class Enqueue>
bool scan_nodewise_edges(View& view, const automaton& machine, const product_state& current, Enqueue& enqueue) {
    constexpr bool backward = Direction == traversal_direction::backward;
    constexpr bool inverse = PredicateDirection == predicate_direction::inverse;
    constexpr auto direction = backward != inverse ? edge_direction::incoming : edge_direction::outgoing;
    uint64_t previous_predicate = std::numeric_limits<uint64_t>::max();
    uint64_t states = 0;
    return for_each_nodewise_edge<direction>(view, current.node, [&](uint64_t predicate, uint64_t node) {
        if (predicate != previous_predicate) {
            previous_predicate = predicate;
            states = nodewise_transition<Direction, PredicateDirection>(machine, current, predicate);
        }
        return enqueue(node, states);
    });
}

template <traversal_direction Direction, predicate_direction PredicateDirection, class Predicates>
std::size_t collect_active_nodewise_predicates(const automaton& machine, const product_state& current,
                                               Predicates& predicates) {
    constexpr bool inverse = PredicateDirection == predicate_direction::inverse;
    std::size_t count = 0;
    for (const auto& label : machine.labels()) {
        if (label.inverse != inverse) {
            continue;
        }
        const auto states = nodewise_transition<Direction, PredicateDirection>(machine, current, label.graph_predicate);
        if (states != 0) {
            predicates[count++] = active_predicate{label.graph_predicate, states};
        }
    }
    return count;
}

template <edge_direction Direction, class View, class Predicates, class Enqueue>
bool probe_active_nodewise_predicates(View& view, uint64_t node, const Predicates& predicates, std::size_t count,
                                      Enqueue& enqueue) {
    for (std::size_t position = 0; position < count; ++position) {
        const auto& predicate = predicates[position];
        if (!for_each_nodewise_neighbor<Direction>(view, node, predicate.predicate, [&](uint64_t neighbor) {
                return enqueue(neighbor, predicate.states);
            })) {
            return false;
        }
    }
    return true;
}

template <edge_direction Direction, class View, class Predicates, class Enqueue>
bool intersect_active_nodewise_predicates(View& view, uint64_t node, const Predicates& predicates, std::size_t count,
                                          Enqueue& enqueue) {
    const auto visit_neighbor = [&](uint64_t node, uint64_t states) { return enqueue(node, states); };
    if (count == 1) {
        return for_each_nodewise_neighbor<Direction>(view, node, predicates.front().predicate, [&](uint64_t neighbor) {
            return visit_neighbor(neighbor, predicates.front().states);
        });
    }
    return for_each_matching_nodewise_neighbor<Direction>(view, node, predicates, count, visit_neighbor);
}

template <traversal_direction Direction, predicate_direction PredicateDirection, class Index, class View, class Enqueue>
bool expand_nodewise_direction(Index& index, View& view, const automaton& machine, const product_state& current,
                               Enqueue& enqueue) {
    constexpr bool backward = Direction == traversal_direction::backward;
    constexpr bool inverse = PredicateDirection == predicate_direction::inverse;
    constexpr auto edge_direction = backward != inverse ? edge_direction::incoming : edge_direction::outgoing;
    std::array<active_predicate, std::numeric_limits<uint64_t>::digits> active_predicates;
    const auto active_count =
        collect_active_nodewise_predicates<Direction, PredicateDirection>(machine, current, active_predicates);
    if (active_count == 0) {
        return true;
    }

    const auto edge_count =
        nodewise_degree_up_to<edge_direction>(index, current.node, static_cast<uint64_t>(active_count) + 1);
    if (edge_count == 0) {
        return true;
    }
    if (active_count >= edge_count) {
        return scan_nodewise_edges<Direction, PredicateDirection>(view, machine, current, enqueue);
    }

    if constexpr (View::use_predicate_intersection) {
        return intersect_active_nodewise_predicates<edge_direction>(view, current.node, active_predicates, active_count,
                                                                    enqueue);
    } else {
        return probe_active_nodewise_predicates<edge_direction>(view, current.node, active_predicates, active_count,
                                                                enqueue);
    }
}

} // namespace detail

template <class Index>
template <detail::traversal_direction Direction, detail::predicate_direction PredicateDirection, class Enqueue>
bool algorithm<Index>::expand_nodewise_direction(const detail::product_state& current, Enqueue& enqueue) {
    return detail::expand_nodewise_direction<Direction, PredicateDirection>(*m_index, m_view, m_automaton, current,
                                                                            enqueue);
}

template <class Index>
template <detail::traversal_direction Direction, class Workspace>
bool algorithm<Index>::enqueue_nodewise_state(uint64_t anchor, uint64_t node, uint64_t states,
                                              const term& target_constraint, const options& options, result& result,
                                              Workspace& workspace) {
    if (states == 0) {
        return true;
    }

    auto entry = workspace.seen.emplace(node, 0).first;
    const auto already_accepted = accepts<Direction>(entry->second);
    states &= ~entry->second;
    if (states == 0) {
        return true;
    }
    entry->second |= states;
    if (!already_accepted && accepts<Direction>(states)) {
        if constexpr (Direction == detail::traversal_direction::forward) {
            if (target_constraint.is_variable || target_constraint.value == node) {
                if (!append_directional_result<Direction>(anchor, node, target_constraint, options, result)) {
                    return false;
                }
                workspace.target_found = !target_constraint.is_variable;
            }
        } else if (!append_directional_result<Direction>(anchor, node, target_constraint, options, result)) {
            return false;
        }
    }
    if (workspace.target_found) {
        return false;
    }
    workspace.frontier.push_back(detail::product_state{node, states});
    return true;
}

template <class Index>
template <detail::traversal_direction Direction>
bool algorithm<Index>::evaluate_nodewise(uint64_t anchor, const term& target_constraint, const options& options,
                                         clock_type::time_point start, result& result) {
    constexpr bool backward = Direction == detail::traversal_direction::backward;
    detail::nodewise_workspace workspace;
    const auto initial_states = backward ? m_automaton.final_states() : m_automaton.initial_states();
    if (!enqueue_nodewise_state<Direction>(anchor, anchor, initial_states, target_constraint, options, result,
                                           workspace)) {
        return workspace.target_found;
    }

    while (!workspace.frontier.empty()) {
        if (expired(start, options)) {
            result.status = completion::timed_out;
            return false;
        }

        const auto current = workspace.frontier.front();
        workspace.frontier.pop_front();
        auto enqueue_unseen_states = [&](uint64_t node, uint64_t states) {
            return enqueue_nodewise_state<Direction>(anchor, node, states, target_constraint, options, result,
                                                     workspace);
        };

        if (!expand_nodewise_direction<Direction, detail::predicate_direction::forward>(current,
                                                                                        enqueue_unseen_states) ||
            !expand_nodewise_direction<Direction, detail::predicate_direction::inverse>(current,
                                                                                        enqueue_unseen_states)) {
            return workspace.target_found;
        }
    }
    return true;
}

} // namespace cgd::rpq

#endif // CGD_RPQ_DETAIL_ALGORITHM_NODEWISE_HPP
