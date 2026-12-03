#ifndef QUERY_RPQ_DETAIL_RPQ_ALGORITHM_COMMON_HPP
#define QUERY_RPQ_DETAIL_RPQ_ALGORITHM_COMMON_HPP

#include <query/rpq/detail/rpq_algorithm_declaration.hpp>

namespace rpq {

template <class Index> bool rpq_algorithm<Index>::expired(clock_type::time_point start, uint64_t timeout_seconds) {
    return std::chrono::duration_cast<std::chrono::seconds>(clock_type::now() - start).count() >=
           static_cast<int64_t>(timeout_seconds);
}

template <class Index>
bool rpq_algorithm<Index>::append_result(uint64_t left, uint64_t right, const rpq_options& options,
                                         rpq_result& result) const {
    result.pairs.emplace_back(left, right);
    if (result.pairs.size() >= options.result_limit) {
        result.completion = rpq_completion::result_limit_reached;
        return false;
    }
    return true;
}

template <class Index>
bool rpq_algorithm<Index>::add_result(uint64_t left, uint64_t right, const rpq_options& options, rpq_result& result,
                                      result_set_type& seen_results) const {
    const std::pair<uint64_t, uint64_t> pair{left, right};
    if (seen_results.insert(pair).second) {
        return append_result(left, right, options, result);
    }
    return true;
}

template <class Index>
template <detail::traversal_direction Direction>
bool rpq_algorithm<Index>::append_directional_result(uint64_t anchor, uint64_t node, const rpq_term& target_constraint,
                                                     const rpq_options& options, rpq_result& result) const {
    if constexpr (Direction == detail::traversal_direction::forward) {
        if (!target_constraint.is_variable && target_constraint.value != node) {
            return true;
        }
        return append_result(anchor, node, options, result);
    } else {
        return append_result(node, anchor, options, result);
    }
}

template <class Index>
template <detail::traversal_direction Direction>
bool rpq_algorithm<Index>::accepts(uint64_t states) const {
    if constexpr (Direction == detail::traversal_direction::backward) {
        return m_automaton.accepts_backward(states);
    } else {
        return m_automaton.accepts_forward(states);
    }
}

template <class Index>
template <class ForwardEvaluation, class BackwardEvaluation>
void rpq_algorithm<Index>::run_endpoint_traversal(const rpq_term& left, const rpq_term& right, bool repeated_variable,
                                                  ForwardEvaluation&& evaluate_forward,
                                                  BackwardEvaluation&& evaluate_backward) {
    if (left.is_variable && !right.is_variable) {
        evaluate_backward(right.value);
        return;
    }
    if (!left.is_variable) {
        evaluate_forward(left.value, right);
        return;
    }
    detail::for_each_node(*m_index, [&](uint64_t source) {
        const auto target_constraint = repeated_variable ? rpq_term::constant(source) : right;
        return evaluate_forward(source, target_constraint);
    });
}

template <class Index>
rpq_algorithm<Index>::rpq_algorithm(index_type& index, const std::string& expression,
                                    const predicate_map_type& predicates)
    : m_index(&index), m_view(index), m_automaton(expression, predicates) {}

} // namespace rpq

#endif // QUERY_RPQ_DETAIL_RPQ_ALGORITHM_COMMON_HPP
