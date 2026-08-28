#ifndef CGD_RPQ_DETAIL_ALGORITHM_COMMON_HPP
#define CGD_RPQ_DETAIL_ALGORITHM_COMMON_HPP

#include <cgd/rpq/detail/algorithm_declaration.hpp>

namespace cgd::rpq {

template <class Index> bool algorithm<Index>::expired(clock_type::time_point start, const options& options) {
    if (options.context != nullptr) {
        return options.context->expired();
    }
    return std::chrono::duration_cast<std::chrono::seconds>(clock_type::now() - start).count() >=
           static_cast<int64_t>(options.timeout_seconds);
}

template <class Index>
bool algorithm<Index>::append_result(uint64_t left, uint64_t right, const options& options, result& result) const {
    result.pairs.emplace_back(left, right);
    if (result.pairs.size() >= options.result_limit) {
        result.status = completion::result_limit_reached;
        return false;
    }
    return true;
}

template <class Index>
bool algorithm<Index>::add_result(uint64_t left, uint64_t right, const options& options, result& result,
                                  result_set_type& seen_results) const {
    const std::pair<uint64_t, uint64_t> pair{left, right};
    if (seen_results.insert(pair).second) {
        return append_result(left, right, options, result);
    }
    return true;
}

template <class Index>
template <detail::traversal_direction Direction>
bool algorithm<Index>::append_directional_result(uint64_t anchor, uint64_t node, const term& target_constraint,
                                                 const options& options, result& result) const {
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
bool algorithm<Index>::accepts(uint64_t states) const {
    if constexpr (Direction == detail::traversal_direction::backward) {
        return m_automaton.accepts_backward(states);
    } else {
        return m_automaton.accepts_forward(states);
    }
}

template <class Index>
template <class ForwardEvaluation, class BackwardEvaluation>
void algorithm<Index>::run_endpoint_traversal(const term& left, const term& right, bool repeated_variable,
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
        const auto target_constraint = repeated_variable ? term::constant(source) : right;
        return evaluate_forward(source, target_constraint);
    });
}

template <class Index>
algorithm<Index>::algorithm(index_type& index, const std::string& expression, const predicate_map_type& predicates)
    : m_index(&index), m_view(index), m_automaton(expression, predicates) {}

template <class Index>
algorithm<Index>::algorithm(index_type& index, cgd::rpq::automaton automaton)
    : m_index(&index), m_view(index), m_automaton(std::move(automaton)) {}

} // namespace cgd::rpq

#endif // CGD_RPQ_DETAIL_ALGORITHM_COMMON_HPP
