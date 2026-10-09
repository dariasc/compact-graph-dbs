#ifndef CGD_RPQ_DETAIL_ALGORITHM_NODEWISE_HPP
#define CGD_RPQ_DETAIL_ALGORITHM_NODEWISE_HPP

#include <array>
#include <limits>

#include <cgd/rpq/automaton.hpp>
#include <cgd/rpq/backends/index.hpp>
#include <cgd/rpq/backends/ring_wavelet.hpp>
#include <cgd/rpq/detail/algorithm_state.hpp>

namespace cgd::rpq {

namespace detail {

struct active_predicate {
    uint64_t predicate = 0;
    uint64_t states = 0;
};

template <edge_direction Direction, class Index>
uint64_t nodewise_degree_up_to(Index& index, uint64_t node, uint64_t limit) {
    if constexpr (Direction == edge_direction::incoming) {
        return incoming_degree_up_to(index, node, limit);
    } else {
        return outgoing_degree_up_to(index, node, limit);
    }
}

template <edge_direction Direction, class View, class Transition, class Enqueue>
bool for_each_matching_nodewise_edge(View& view, uint64_t node, Transition&& transition, Enqueue&& enqueue) {
    if constexpr (Direction == edge_direction::incoming) {
        return view.for_each_incoming_matching(node, std::forward<Transition>(transition),
                                               std::forward<Enqueue>(enqueue));
    } else {
        return view.for_each_outgoing_matching(node, std::forward<Transition>(transition),
                                               std::forward<Enqueue>(enqueue));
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

template <traversal_direction Direction, predicate_direction PredicateDirection>
const active_predicates_entry& nodewise_active_predicates(const automaton& machine, uint64_t states) {
    if constexpr (Direction == traversal_direction::forward) {
        if constexpr (PredicateDirection == predicate_direction::forward) {
            return machine.active_predicates_forward(states);
        } else {
            return machine.active_predicates_forward_inverse(states);
        }
    } else {
        if constexpr (PredicateDirection == predicate_direction::forward) {
            return machine.active_predicates_backward(states);
        } else {
            return machine.active_predicates_backward_inverse(states);
        }
    }
}

template <traversal_direction Direction, predicate_direction PredicateDirection, class View, class Enqueue>
bool scan_nodewise_edges(View& view, const automaton& machine, const product_state& current, Enqueue& enqueue) {
    constexpr bool backward = Direction == traversal_direction::backward;
    constexpr bool inverse = PredicateDirection == predicate_direction::inverse;
    constexpr auto direction = backward != inverse ? edge_direction::incoming : edge_direction::outgoing;
    const auto& active = nodewise_active_predicates<Direction, PredicateDirection>(machine, current.automaton_states);
    return for_each_matching_nodewise_edge<direction>(
        view, current.node,
        [&](uint64_t predicate) -> uint64_t {
            for (std::size_t i = 0; i < active.size(); ++i) {
                if (active[i].predicate == predicate) {
                    return active[i].states;
                }
            }
            return 0;
        },
        enqueue);
}

template <traversal_direction Direction, predicate_direction PredicateDirection, class Predicates>
std::size_t collect_active_nodewise_predicates(const automaton& machine, const product_state& current,
                                               Predicates& predicates) {
    const auto& active = nodewise_active_predicates<Direction, PredicateDirection>(machine, current.automaton_states);
    for (std::size_t i = 0; i < active.size(); ++i) {
        predicates[i] = active[i];
    }
    return active.size();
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

    const auto& active = nodewise_active_predicates<Direction, PredicateDirection>(machine, current.automaton_states);
    const auto active_count = active.size();
    if (active_count == 0) {
        return true;
    }

    if (active_count == 1) {
        const auto& predicate = active.front();
        return for_each_nodewise_neighbor<edge_direction>(view, current.node, predicate.predicate,
                                                          [&](uint64_t neighbor) {
                                                              return enqueue(neighbor, predicate.states);
                                                          });
    }

    const auto edge_count =
        nodewise_degree_up_to<edge_direction>(index, current.node, static_cast<uint64_t>(active_count) + 1);
    if (edge_count == 0) {
        return true;
    }
    if (active_count >= edge_count) {
        return for_each_matching_nodewise_edge<edge_direction>(
            view, current.node,
            [&](uint64_t predicate) -> uint64_t {
                for (std::size_t i = 0; i < active_count; ++i) {
                    if (active[i].predicate == predicate) {
                        return active[i].states;
                    }
                }
                return 0;
            },
            enqueue);
    }

    if constexpr (View::use_predicate_intersection) {
        return intersect_active_nodewise_predicates<edge_direction>(view, current.node, active, active_count,
                                                                    enqueue);
    } else {
        return probe_active_nodewise_predicates<edge_direction>(view, current.node, active, active_count,
                                                                enqueue);
    }
}

} // namespace detail

} // namespace cgd::rpq

#endif // CGD_RPQ_DETAIL_ALGORITHM_NODEWISE_HPP
