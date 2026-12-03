#ifndef QUERY_RPQ_DETAIL_RPQ_ALGORITHM_QUERY_HPP
#define QUERY_RPQ_DETAIL_RPQ_ALGORITHM_QUERY_HPP

#include <query/rpq/detail/rpq_algorithm_common.hpp>
#include <query/rpq/rpq_index_traits.hpp>
#include <query/rpq/rpq_wavelet_index.hpp>

namespace rpq {

template <class Index>
rpq_result rpq_algorithm<Index>::query(const rpq_term& left, const rpq_term& right, const rpq_options& options) {
    if (m_automaton.kind() == rpq::automaton::expression_kind::single_label) {
        throw single_label_path_error();
    }

    rpq_result result;
    if (options.result_limit == 0) {
        result.completion = rpq_completion::result_limit_reached;
        return result;
    }
    using access_type = detail::wavelet_index_access<index_type>;
    if ((!left.is_variable && (left.value == 0 || !detail::contains_node(*m_index, left.value))) ||
        (!right.is_variable && (right.value == 0 || !detail::contains_node(*m_index, right.value)))) {
        return result;
    }

    std::unordered_set<std::pair<uint64_t, uint64_t>, detail::pair_hash> seen_results;
    const auto start = clock_type::now();
    const bool repeated_variable = left.is_variable && right.is_variable && left.value == right.value;

    if (options.evaluation != rpq_evaluation::nodewise) {
        if constexpr (!detail::supports_wavelet_v<index_type>) {
            throw std::invalid_argument("wavelet RPQ evaluation requires a Ring-family index");
        } else {
            if (options.evaluation == rpq_evaluation::batched) {
                if constexpr (!access_type::supports_node_batches) {
                    throw std::invalid_argument("batched RPQ evaluation requires a uRing index");
                }
            }
            if (m_automaton.kind() == rpq::automaton::expression_kind::alternatives) {
                evaluate_alternatives(left, right, options, start, result, seen_results);
                return result;
            }
            if (m_automaton.kind() == rpq::automaton::expression_kind::two_label_path) {
                evaluate_two_step_path(left, right, options, start, result, seen_results);
                return result;
            }

            evaluate_wavelet_query(left, right, options, start, repeated_variable, result);
            return result;
        }
    }

    using direction = detail::traversal_direction;
    run_endpoint_traversal(
        left, right, repeated_variable,
        [&](uint64_t source, const rpq_term& target_constraint) {
            return evaluate_nodewise<direction::forward>(source, target_constraint, options, start, result);
        },
        [&](uint64_t target) {
            return evaluate_nodewise<direction::backward>(target, rpq_term::variable(), options, start, result);
        });
    return result;
}

} // namespace rpq

#endif // QUERY_RPQ_DETAIL_RPQ_ALGORITHM_QUERY_HPP
