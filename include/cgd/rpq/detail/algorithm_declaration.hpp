#ifndef CGD_RPQ_DETAIL_ALGORITHM_DECLARATION_HPP
#define CGD_RPQ_DETAIL_ALGORITHM_DECLARATION_HPP

#include <chrono>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include <absl/container/flat_hash_set.h>

#include <cgd/rpq/automaton.hpp>
#include <cgd/rpq/detail/algorithm_state.hpp>
#include <cgd/rpq/backends/index.hpp>
#include <cgd/rpq/evaluation.hpp>
#include <cgd/query/execution.hpp>

namespace cgd::rpq {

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
    using result_set_type = absl::flat_hash_set<std::pair<uint64_t, uint64_t>, detail::pair_hash>;

    index_type* m_index;
    detail::index_view<index_type> m_view;
    cgd::rpq::automaton m_automaton;

    static bool expired(clock_type::time_point start, const options& options);

    bool append_result(uint64_t left, uint64_t right, const options& options, result& result) const;
    bool add_result(uint64_t left, uint64_t right, const options& options, result& result,
                    result_set_type& seen_results) const;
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
