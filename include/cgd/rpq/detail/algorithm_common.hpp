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

namespace detail {

template <class Index>
std::size_t index_predicate_count(const Index& index) {
    if constexpr (requires { index.max_predicate(); }) {
        return static_cast<std::size_t>(index.max_predicate()) + 1;
    } else if constexpr (requires { index.max_p(); }) {
        return static_cast<std::size_t>(index.max_p()) + 1;
    } else {
        return 0;
    }
}

} // namespace detail

template <class Index>
algorithm<Index>::algorithm(index_type& index, const std::string& expression, const predicate_map_type& predicates)
    : m_index(&index), m_view(index), m_automaton(expression, predicates, detail::index_predicate_count(index)) {}

template <class Index>
algorithm<Index>::algorithm(index_type& index, cgd::rpq::automaton automaton)
    : m_index(&index), m_view(index), m_automaton(std::move(automaton)) {}

} // namespace cgd::rpq

#endif // CGD_RPQ_DETAIL_ALGORITHM_COMMON_HPP
