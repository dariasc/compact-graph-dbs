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

#include <algorithm>
#include <vector>

namespace detail {

struct boundary_predicate {
    uint64_t predicate = 0;
    bool is_subject = true;
};

template <class Machine>
std::vector<boundary_predicate> get_boundary_predicates(const Machine& machine, traversal_direction direction) {
    std::vector<boundary_predicate> result;
    if (direction == traversal_direction::forward) {
        const auto states = machine.initial_states();
        const auto& fwd = machine.active_predicates_forward(states);
        for (std::size_t i = 0; i < fwd.size(); ++i) {
            result.push_back(boundary_predicate{fwd[i].predicate, true});
        }
        const auto& fwd_inv = machine.active_predicates_forward_inverse(states);
        for (std::size_t i = 0; i < fwd_inv.size(); ++i) {
            result.push_back(boundary_predicate{fwd_inv[i].predicate, false});
        }
    } else {
        const auto states = machine.final_states();
        const auto& bwd = machine.active_predicates_backward(states);
        for (std::size_t i = 0; i < bwd.size(); ++i) {
            result.push_back(boundary_predicate{bwd[i].predicate, false});
        }
        const auto& bwd_inv = machine.active_predicates_backward_inverse(states);
        for (std::size_t i = 0; i < bwd_inv.size(); ++i) {
            result.push_back(boundary_predicate{bwd_inv[i].predicate, true});
        }
    }
    return result;
}

template <class Index>
uint64_t estimate_boundary_cost(Index& index, const std::vector<boundary_predicate>& predicates) {
    uint64_t cost = 0;
    for (const auto& bp : predicates) {
        const auto card = predicate_endpoint_cardinality(index, bp.predicate, bp.is_subject);
        cost = card > std::numeric_limits<uint64_t>::max() - cost ? std::numeric_limits<uint64_t>::max() : cost + card;
    }
    return cost;
}

} // namespace detail

template <class Index>
template <class ForwardEvaluation, class BackwardEvaluation>
void algorithm<Index>::run_endpoint_traversal(const term& left, const term& right, bool repeated_variable,
                                              ForwardEvaluation&& evaluate_forward,
                                              BackwardEvaluation&& evaluate_backward) {
    if (left.is_variable && !right.is_variable) {
        evaluate_backward(right.value, left);
        return;
    }
    if (!left.is_variable) {
        evaluate_forward(left.value, right);
        return;
    }

    if (m_automaton.accepts_forward(m_automaton.initial_states())) {
        detail::for_each_node(*m_index, [&](uint64_t source) {
            const auto target_constraint = repeated_variable ? term::constant(source) : right;
            return evaluate_forward(source, target_constraint);
        });
        return;
    }

    const auto fwd_predicates = detail::get_boundary_predicates(m_automaton, detail::traversal_direction::forward);
    const auto bwd_predicates = detail::get_boundary_predicates(m_automaton, detail::traversal_direction::backward);
    const auto fwd_cost = detail::estimate_boundary_cost(*m_index, fwd_predicates);
    const auto bwd_cost = detail::estimate_boundary_cost(*m_index, bwd_predicates);

    if (fwd_predicates.empty() || fwd_cost == 0 || bwd_predicates.empty() || bwd_cost == 0) {
        return;
    }

    const bool use_forward = fwd_cost <= bwd_cost;
    const auto& active_predicates = use_forward ? fwd_predicates : bwd_predicates;

    if constexpr (requires { m_index->get_trie(0); m_index->max_predicate(); }) {
        if (active_predicates.size() == 1) {
            const auto& bp = active_predicates.front();
            detail::for_each_predicate_endpoint(*m_index, bp.predicate, bp.is_subject, [&](uint64_t candidate) {
                if (use_forward) {
                    const auto target_constraint = repeated_variable ? term::constant(candidate) : right;
                    return evaluate_forward(candidate, target_constraint);
                } else {
                    const auto target_constraint = repeated_variable ? term::constant(candidate) : left;
                    return evaluate_backward(candidate, target_constraint);
                }
            });
            return;
        }

        std::vector<uint64_t> candidates;
        candidates.reserve(use_forward ? fwd_cost : bwd_cost);
        for (const auto& bp : active_predicates) {
            detail::for_each_predicate_endpoint(*m_index, bp.predicate, bp.is_subject, [&](uint64_t candidate) {
                candidates.push_back(candidate);
                return true;
            });
        }
        std::sort(candidates.begin(), candidates.end());
        candidates.erase(std::unique(candidates.begin(), candidates.end()), candidates.end());
        for (const auto candidate : candidates) {
            if (use_forward) {
                const auto target_constraint = repeated_variable ? term::constant(candidate) : right;
                if (!evaluate_forward(candidate, target_constraint)) {
                    return;
                }
            } else {
                const auto target_constraint = repeated_variable ? term::constant(candidate) : left;
                if (!evaluate_backward(candidate, target_constraint)) {
                    return;
                }
            }
        }
    } else {
        if (use_forward) {
            detail::for_each_node(*m_index, [&](uint64_t source) {
                const auto target_constraint = repeated_variable ? term::constant(source) : right;
                return evaluate_forward(source, target_constraint);
            });
        } else {
            detail::for_each_node(*m_index, [&](uint64_t target) {
                const auto target_constraint = repeated_variable ? term::constant(target) : left;
                return evaluate_backward(target, target_constraint);
            });
        }
    }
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
