#ifndef QUERY_RPQ_DETAIL_RPQ_ALGORITHM_SHORTCUTS_HPP
#define QUERY_RPQ_DETAIL_RPQ_ALGORITHM_SHORTCUTS_HPP

#include <algorithm>

#include <query/rpq/detail/rpq_algorithm_common.hpp>
#include <query/rpq/rpq_wavelet_index.hpp>

namespace rpq {

template <class Index>
uint64_t rpq_algorithm<Index>::estimate_boundary_cost(detail::traversal_direction direction) const {
    const bool forward = direction == detail::traversal_direction::forward;
    using access_type = detail::wavelet_index_access<index_type>;
    std::vector<uint64_t> predicates;
    const auto states = forward ? m_automaton.initial_states() : m_automaton.final_states();
    for (const auto& label : m_automaton.labels()) {
        const auto next = forward ? m_automaton.next_forward_graph(states, label.graph_predicate, label.inverse)
                                  : m_automaton.next_backward_graph(states, label.graph_predicate, label.inverse);
        if (next != 0) {
            predicates.push_back(label.graph_predicate);
        }
    }
    std::sort(predicates.begin(), predicates.end());
    predicates.erase(std::unique(predicates.begin(), predicates.end()), predicates.end());
    uint64_t cost = 0;
    for (const auto predicate : predicates) {
        const auto cardinality = access_type::predicate_cardinality(*m_index, predicate);
        cost = cardinality > std::numeric_limits<uint64_t>::max() - cost ? std::numeric_limits<uint64_t>::max()
                                                                         : cost + cardinality;
    }
    return cost;
}

template <class Index>
template <class Callback>
bool rpq_algorithm<Index>::for_each_labeled_neighbor(uint64_t node, const rpq::automaton::label_type& label,
                                                     detail::traversal_direction direction, Callback&& callback) {
    const bool reverse = direction == detail::traversal_direction::backward;
    const bool incoming = label.inverse != reverse;
    if (incoming) {
        return m_view.for_each_incoming(node, label.graph_predicate, std::forward<Callback>(callback));
    }
    return m_view.for_each_outgoing(node, label.graph_predicate, std::forward<Callback>(callback));
}

template <class Index>
bool rpq_algorithm<Index>::evaluate_alternatives(
    const rpq_term& left, const rpq_term& right, const rpq_options& options, clock_type::time_point start,
    rpq_result& result, std::unordered_set<std::pair<uint64_t, uint64_t>, detail::pair_hash>& seen_results) {
    const auto& labels = m_automaton.simple_labels();
    const bool repeated_variable = left.is_variable && right.is_variable && left.value == right.value;
    using direction = detail::traversal_direction;

    auto visit_from = [&](uint64_t node, const auto& label, direction traversal) {
        if (expired(start, options.timeout_seconds)) {
            result.completion = rpq_completion::timed_out;
            return false;
        }
        const bool reverse = traversal == direction::backward;
        return for_each_labeled_neighbor(node, label, traversal, [&](uint64_t neighbor) {
            const auto u = reverse ? neighbor : node;
            const auto v = reverse ? node : neighbor;
            if ((!left.is_variable && left.value != u) || (!right.is_variable && right.value != v) ||
                (repeated_variable && u != v)) {
                return true;
            }
            return add_result(u, v, options, result, seen_results);
        });
    };

    if (!left.is_variable) {
        for (const auto& label : labels) {
            if (!visit_from(left.value, label, direction::forward)) {
                return false;
            }
        }
        return true;
    }
    if (!right.is_variable) {
        for (const auto& label : labels) {
            if (!visit_from(right.value, label, direction::backward)) {
                return false;
            }
        }
        return true;
    }

    for (const auto& label : labels) {
        auto visit_source = [&](uint64_t source) { return visit_from(source, label, direction::forward); };
        const auto completed = label.inverse ? detail::for_each_object(*m_index, visit_source)
                                             : detail::for_each_subject(*m_index, visit_source);
        if (!completed) {
            return false;
        }
    }
    return true;
}

template <class Index>
bool rpq_algorithm<Index>::evaluate_two_step_path(
    const rpq_term& left, const rpq_term& right, const rpq_options& options, clock_type::time_point start,
    rpq_result& result, std::unordered_set<std::pair<uint64_t, uint64_t>, detail::pair_hash>& seen_results) {
    const auto& labels = m_automaton.simple_labels();
    const bool repeated_variable = left.is_variable && right.is_variable && left.value == right.value;
    using direction = detail::traversal_direction;

    auto evaluate_step = [&](uint64_t origin, direction traversal) {
        if (expired(start, options.timeout_seconds)) {
            result.completion = rpq_completion::timed_out;
            return false;
        }
        const bool backward = traversal == direction::backward;
        const auto& first_label = backward ? labels[1] : labels[0];
        const auto& second_label = backward ? labels[0] : labels[1];
        return for_each_labeled_neighbor(origin, first_label, traversal, [&](uint64_t middle) {
            return for_each_labeled_neighbor(middle, second_label, traversal, [&](uint64_t dest) {
                const auto u = backward ? dest : origin;
                const auto v = backward ? origin : dest;
                if ((!left.is_variable && left.value != u) || (!right.is_variable && right.value != v) ||
                    (repeated_variable && u != v)) {
                    return true;
                }
                return add_result(u, v, options, result, seen_results);
            });
        });
    };

    if (!left.is_variable) {
        return evaluate_step(left.value, direction::forward);
    }
    if (!right.is_variable) {
        return evaluate_step(right.value, direction::backward);
    }

    const auto traversal = estimate_boundary_cost(direction::forward) <= estimate_boundary_cost(direction::backward)
                               ? direction::forward
                               : direction::backward;
    const bool forward = traversal == direction::forward;
    const auto& origin_label = forward ? labels[0] : labels[1];
    auto visit_origin = [&](uint64_t origin) { return evaluate_step(origin, traversal); };
    return (origin_label.inverse == forward) ? detail::for_each_object(*m_index, visit_origin)
                                             : detail::for_each_subject(*m_index, visit_origin);
}

} // namespace rpq

#endif // QUERY_RPQ_DETAIL_RPQ_ALGORITHM_SHORTCUTS_HPP
