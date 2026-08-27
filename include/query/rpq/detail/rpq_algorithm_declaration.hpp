#ifndef QUERY_RPQ_DETAIL_RPQ_ALGORITHM_DECLARATION_HPP
#define QUERY_RPQ_DETAIL_RPQ_ALGORITHM_DECLARATION_HPP

#include <chrono>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

#include <query/rpq/automaton.hpp>
#include <query/rpq/detail/rpq_algorithm_state.hpp>
#include <query/rpq/rpq_index_view.hpp>

namespace rpq {

namespace detail {
struct wavelet_workspace;
enum class traversal_direction { forward, backward };
enum class predicate_direction { forward, inverse };
enum class edge_direction { outgoing, incoming };
enum class selective_ring_expansion { disabled, enabled };
} // namespace detail

struct rpq_term {
    bool is_variable = true;
    uint64_t value = 0;

    static rpq_term variable(uint64_t variable_id = 0) {
        return rpq_term{true, variable_id};
    }

    static rpq_term constant(uint64_t value) {
        return rpq_term{false, value};
    }
};

enum class rpq_evaluation { nodewise, selective, batched };

enum class rpq_completion { complete, result_limit_reached, timed_out };

class single_label_path_error : public std::logic_error {
  public:
    single_label_path_error() : std::logic_error("single-label paths must be evaluated as basic graph patterns") {}
};

struct rpq_options {
    uint64_t result_limit = std::numeric_limits<uint64_t>::max();
    uint64_t timeout_seconds = 600;
    rpq_evaluation evaluation = rpq_evaluation::nodewise;
};

struct rpq_result {
    std::vector<std::pair<uint64_t, uint64_t>> pairs;
    rpq_completion completion = rpq_completion::complete;
};

template <class Index> class rpq_algorithm {
  public:
    using index_type = Index;
    using predicate_map_type = rpq::automaton::predicate_map_type;

  private:
    using clock_type = std::chrono::steady_clock;
    using result_set_type = std::unordered_set<std::pair<uint64_t, uint64_t>, detail::pair_hash>;

    index_type* m_index;
    detail::rpq_index_view<index_type> m_view;
    rpq::automaton m_automaton;

    static bool expired(clock_type::time_point start, uint64_t timeout_seconds);

    bool append_result(uint64_t left, uint64_t right, const rpq_options& options, rpq_result& result) const;
    bool add_result(uint64_t left, uint64_t right, const rpq_options& options, rpq_result& result,
                    result_set_type& seen_results) const;
    template <detail::traversal_direction Direction>
    bool append_directional_result(uint64_t anchor, uint64_t node, const rpq_term& target_constraint,
                                   const rpq_options& options, rpq_result& result) const;
    template <detail::traversal_direction Direction> bool accepts(uint64_t states) const;
    template <class ForwardEvaluation, class BackwardEvaluation>
    void run_endpoint_traversal(const rpq_term& left, const rpq_term& right, bool repeated_variable,
                                ForwardEvaluation&& evaluate_forward, BackwardEvaluation&& evaluate_backward);

    // Shortcuts for expression shapes that do not need product traversal.
    uint64_t estimate_boundary_cost(detail::traversal_direction direction) const;
    template <class Callback>
    bool for_each_labeled_neighbor(uint64_t node, const rpq::automaton::label_type& label,
                                   detail::traversal_direction direction, Callback&& callback);
    bool evaluate_alternatives(const rpq_term& left, const rpq_term& right, const rpq_options& options,
                               clock_type::time_point start, rpq_result& result, result_set_type& seen_results);
    bool evaluate_two_step_path(const rpq_term& left, const rpq_term& right, const rpq_options& options,
                                clock_type::time_point start, rpq_result& result, result_set_type& seen_results);

    // Node-at-a-time product traversal.
    template <detail::traversal_direction Direction, detail::predicate_direction PredicateDirection, class Enqueue>
    bool expand_nodewise_direction(const detail::product_state& current, Enqueue& enqueue);
    template <detail::traversal_direction Direction, class Workspace>
    bool enqueue_nodewise_state(uint64_t anchor, uint64_t node, uint64_t states, const rpq_term& target_constraint,
                                const rpq_options& options, rpq_result& result, Workspace& workspace);
    template <detail::traversal_direction Direction>
    bool evaluate_nodewise(uint64_t anchor, const rpq_term& target_constraint, const rpq_options& options,
                           clock_type::time_point start, rpq_result& result);

    // Wavelet traversal shared by selective and batched evaluation.
    template <detail::predicate_direction PredicateDirection, class Transition, class Emit>
    bool try_expand_selective_ring_outgoing(uint64_t node, Transition& transition, Emit& emit);

    template <class Frontier, detail::selective_ring_expansion RingExpansion, detail::traversal_direction Direction>
    bool evaluate_wavelet(uint64_t anchor, const rpq_term& target_constraint, const rpq_options& options,
                          clock_type::time_point start, rpq_result& result, detail::wavelet_workspace& workspace);

    void evaluate_wavelet_query(const rpq_term& left, const rpq_term& right, const rpq_options& options,
                                clock_type::time_point start, bool repeated_variable, rpq_result& result);

  public:
    // Predicate IDs must be nonzero and present in index.
    rpq_algorithm(index_type& index, const std::string& expression, const predicate_map_type& predicates);

    rpq_result query(const rpq_term& left, const rpq_term& right, const rpq_options& options = {});
};

} // namespace rpq

#endif // QUERY_RPQ_DETAIL_RPQ_ALGORITHM_DECLARATION_HPP
