#ifndef CGD_RPQ_DETAIL_ALGORITHM_QUERY_HPP
#define CGD_RPQ_DETAIL_ALGORITHM_QUERY_HPP

#include <cgd/rpq/detail/algorithm_common.hpp>
#include <cgd/rpq/backends/capabilities.hpp>
#include <cgd/rpq/backends/ring_wavelet.hpp>

namespace cgd::rpq {

template <class Index>
result algorithm<Index>::query(const term& left, const term& right, const options& options) {
    if (m_automaton.kind() == cgd::rpq::automaton::expression_kind::single_label) {
        throw single_label_path_error();
    }

    result result;
    if (options.result_limit == 0) {
        result.status = completion::result_limit_reached;
        return result;
    }
    using access_type = detail::ring_wavelet_access<index_type>;
    if ((!left.is_variable && (left.value == 0 || !detail::contains_node(*m_index, left.value))) ||
        (!right.is_variable && (right.value == 0 || !detail::contains_node(*m_index, right.value)))) {
        return result;
    }

    std::unordered_set<std::pair<uint64_t, uint64_t>, detail::pair_hash> seen_results;
    const auto start = clock_type::now();
    const bool repeated_variable = left.is_variable && right.is_variable && left.value == right.value;

    if (options.strategy != evaluation::nodewise) {
        if constexpr (!detail::supports_wavelet_evaluation_v<index_type>) {
            throw std::invalid_argument("wavelet RPQ evaluation requires a Ring-family index");
        } else {
            if (options.strategy == evaluation::batched) {
                if constexpr (!access_type::supports_node_batches) {
                    throw std::invalid_argument("batched RPQ evaluation requires a uRing index");
                }
            }
            if (m_automaton.kind() == cgd::rpq::automaton::expression_kind::alternatives) {
                evaluate_alternatives(left, right, options, start, result, seen_results);
                return result;
            }
            if (m_automaton.kind() == cgd::rpq::automaton::expression_kind::two_label_path) {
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
        [&](uint64_t source, const term& target_constraint) {
            return evaluate_nodewise<direction::forward>(source, target_constraint, options, start, result);
        },
        [&](uint64_t target) {
            return evaluate_nodewise<direction::backward>(target, term::variable(), options, start, result);
        });
    return result;
}

} // namespace rpq

#endif // CGD_RPQ_DETAIL_ALGORITHM_QUERY_HPP
