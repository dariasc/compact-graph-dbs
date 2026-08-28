#ifndef CGD_RPQ_DETAIL_ALGORITHM_DECLARATION_HPP
#define CGD_RPQ_DETAIL_ALGORITHM_DECLARATION_HPP

#include <chrono>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

#include <cgd/rpq/automaton.hpp>
#include <cgd/rpq/detail/algorithm_state.hpp>
#include <cgd/rpq/backends/index.hpp>
#include <cgd/query/execution.hpp>

namespace cgd::rpq {

namespace detail {
struct wavelet_workspace;
enum class traversal_direction { forward, backward };
enum class predicate_direction { forward, inverse };
enum class edge_direction { outgoing, incoming };
enum class selective_ring_expansion { disabled, enabled };
} // namespace detail

struct term {
    bool is_variable = true;
    uint64_t value = 0;

    static term variable(uint64_t variable_id = 0) {
        return term{true, variable_id};
    }

    static term constant(uint64_t value) {
        return term{false, value};
    }
};

enum class evaluation { nodewise, selective, batched };

enum class completion { complete, result_limit_reached, timed_out };

class single_label_path_error : public std::logic_error {
  public:
    single_label_path_error() : std::logic_error("single-label paths must be evaluated as basic graph patterns") {}
};

struct options {
    uint64_t result_limit = std::numeric_limits<uint64_t>::max();
    uint64_t timeout_seconds = 600;
    evaluation strategy = evaluation::nodewise;
    cgd::query::execution_context* context = nullptr;
};

struct result {
    std::vector<std::pair<uint64_t, uint64_t>> pairs;
    completion status = completion::complete;
};

template <class Index> class algorithm {
  public:
    using index_type = Index;
    using predicate_map_type = cgd::rpq::automaton::predicate_map_type;

  private:
    using clock_type = std::chrono::steady_clock;
    using result_set_type = std::unordered_set<std::pair<uint64_t, uint64_t>, detail::pair_hash>;

    index_type* m_index;
    detail::index_view<index_type> m_view;
    cgd::rpq::automaton m_automaton;

    static bool expired(clock_type::time_point start, const options& options);

    bool append_result(uint64_t left, uint64_t right, const options& options, result& result) const;
    bool add_result(uint64_t left, uint64_t right, const options& options, result& result,
                    result_set_type& seen_results) const;
    template <detail::traversal_direction Direction>
    bool append_directional_result(uint64_t anchor, uint64_t node, const term& target_constraint,
                                   const options& options, result& result) const;
    template <detail::traversal_direction Direction> bool accepts(uint64_t states) const;
    template <class ForwardEvaluation, class BackwardEvaluation>
    void run_endpoint_traversal(const term& left, const term& right, bool repeated_variable,
                                ForwardEvaluation&& evaluate_forward, BackwardEvaluation&& evaluate_backward);

    // Shortcuts for expression shapes that do not need product traversal.
    uint64_t estimate_boundary_cost(detail::traversal_direction direction) const;
    template <class Callback>
    bool for_each_labeled_neighbor(uint64_t node, const cgd::rpq::automaton::label_type& label,
                                   detail::traversal_direction direction, Callback&& callback);
    bool evaluate_alternatives(const term& left, const term& right, const options& options,
                               clock_type::time_point start, result& result, result_set_type& seen_results);
    bool evaluate_two_step_path(const term& left, const term& right, const options& options,
                                clock_type::time_point start, result& result, result_set_type& seen_results);

    // Node-at-a-time product traversal.
    template <detail::traversal_direction Direction, detail::predicate_direction PredicateDirection, class Enqueue>
    bool expand_nodewise_direction(const detail::product_state& current, Enqueue& enqueue);
    template <detail::traversal_direction Direction, class Workspace>
    bool enqueue_nodewise_state(uint64_t anchor, uint64_t node, uint64_t states, const term& target_constraint,
                                const options& options, result& result, Workspace& workspace);
    template <detail::traversal_direction Direction>
    bool evaluate_nodewise(uint64_t anchor, const term& target_constraint, const options& options,
                           clock_type::time_point start, result& result);

    // Wavelet traversal shared by selective and batched evaluation.
    template <detail::predicate_direction PredicateDirection, class Transition, class Emit>
    bool try_expand_selective_ring_outgoing(uint64_t node, Transition& transition, Emit& emit);

    template <class Frontier, detail::selective_ring_expansion RingExpansion, detail::traversal_direction Direction>
    bool evaluate_wavelet(uint64_t anchor, const term& target_constraint, const options& options,
                          clock_type::time_point start, result& result, detail::wavelet_workspace& workspace);

    void evaluate_wavelet_query(const term& left, const term& right, const options& options,
                                clock_type::time_point start, bool repeated_variable, result& result);

  public:
    // Predicate IDs must be nonzero and present in index.
    algorithm(index_type& index, const std::string& expression, const predicate_map_type& predicates);
    algorithm(index_type& index, cgd::rpq::automaton automaton);

    index_type& index() {
        return *m_index;
    }

    const cgd::rpq::automaton& machine() const {
        return m_automaton;
    }

    result query(const term& left, const term& right, const options& options = {});
};

} // namespace cgd::rpq

#endif // CGD_RPQ_DETAIL_ALGORITHM_DECLARATION_HPP
