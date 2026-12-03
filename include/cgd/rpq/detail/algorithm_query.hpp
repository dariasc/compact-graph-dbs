#ifndef CGD_RPQ_DETAIL_ALGORITHM_QUERY_HPP
#define CGD_RPQ_DETAIL_ALGORITHM_QUERY_HPP

#include <cgd/rpq/detail/algorithm_common.hpp>
#include <cgd/rpq/session.hpp>

namespace cgd::rpq {

template <class Index> result algorithm<Index>::query(const term& left, const term& right, const options& options) {
    result result;
    if (options.result_limit == 0) {
        result.status = completion::result_limit_reached;
        return result;
    }
    if ((!left.is_variable && (left.value == 0 || !detail::contains_node(*m_index, left.value))) ||
        (!right.is_variable && (right.value == 0 || !detail::contains_node(*m_index, right.value)))) {
        return result;
    }

    const auto start = clock_type::now();
    const bool repeated_variable = left.is_variable && right.is_variable && left.value == right.value;
    detail::validate_evaluation<index_type>(options.strategy);

    if (m_automaton.kind() == cgd::rpq::automaton::expression_kind::single_label) {
        result_set_type seen_results;
        evaluate_alternatives(left, right, options, start, result, seen_results);
        return result;
    }

    if (options.strategy != evaluation::nodewise) {
        if constexpr (detail::supports_wavelet_evaluation_v<index_type>) {
            if (m_automaton.kind() == cgd::rpq::automaton::expression_kind::alternatives) {
                result_set_type seen_results;
                evaluate_alternatives(left, right, options, start, result, seen_results);
                return result;
            }
            if (m_automaton.kind() == cgd::rpq::automaton::expression_kind::two_label_path) {
                result_set_type seen_results;
                evaluate_two_step_path(left, right, options, start, result, seen_results);
                return result;
            }
        }
    }

    cgd::query::execution_options execution_options;
    execution_options.deadline = start + std::chrono::seconds(options.timeout_seconds);
    cgd::query::execution_context local_context(execution_options);
    auto& context = options.context == nullptr ? local_context : *options.context;

    auto evaluate = [&](cgd::rpq::direction traversal, uint64_t anchor, const term& target_constraint) {
        session<index_type> traversal_session(*m_index, m_automaton, traversal, anchor, options.strategy);
        auto append = [&](uint64_t node) {
            return traversal == cgd::rpq::direction::forward ? append_result(anchor, node, options, result)
                                                             : append_result(node, anchor, options, result);
        };

        if (!target_constraint.is_variable) {
            if (traversal_session.contains(target_constraint.value, context) && !append(target_constraint.value)) {
                return false;
            }
        } else {
            for (auto node = traversal_session.next(context); node != 0; node = traversal_session.next(context)) {
                if (!append(node)) {
                    return false;
                }
            }
        }

        if (context.status() == cgd::query::completion::timed_out) {
            result.status = completion::timed_out;
            return false;
        }
        return true;
    };

    run_endpoint_traversal(
        left, right, repeated_variable,
        [&](uint64_t source, const term& target_constraint) {
            return evaluate(cgd::rpq::direction::forward, source, target_constraint);
        },
        [&](uint64_t target, const term& target_constraint) {
            return evaluate(cgd::rpq::direction::backward, target, target_constraint);
        });
    return result;
}

} // namespace cgd::rpq

#endif // CGD_RPQ_DETAIL_ALGORITHM_QUERY_HPP
