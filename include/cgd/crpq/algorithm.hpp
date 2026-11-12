#ifndef CGD_CRPQ_ALGORITHM_HPP
#define CGD_CRPQ_ALGORITHM_HPP

#include <algorithm>
#include <limits>
#include <stdexcept>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <variant>
#include <vector>

#include <cgd/crpq/compiled_query.hpp>
#include <cgd/crpq/detail/fixed_ordering.hpp>
#include <cgd/crpq/detail/mixed_cursor.hpp>
#include <cgd/crpq/detail/table_cursor.hpp>
#include <cgd/crpq/detail/triple_veo_trait.hpp>
#include <cgd/crpq/path_evaluation.hpp>
#include <cgd/crpq/post_verify_algorithm.hpp>
#include <cgd/crpq/query.hpp>
#include <cgd/crpq/table_join_algorithm.hpp>
#include <cgd/crpq/veo/adaptive.hpp>
#include <cgd/crpq/veo/iring.hpp>
#include <cgd/crpq/veo/simple.hpp>
#include <cgd/ltj/join.hpp>
#include <cgd/ltj/veo/simple.hpp>
#include <cgd/rpq/detail/algorithm_common.hpp>

namespace cgd::crpq {

template <class Index, class TripleIterator,
          class VariableOrdering = veo::adaptive<Index, TripleIterator>>
class algorithm {
  public:
    using index_type = Index;
    using triple_iterator_type = TripleIterator;
    using cursor_type = detail::mixed_cursor<index_type, triple_iterator_type>;
    using var_type = typename cursor_type::var_type;
    using value_type = typename cursor_type::value_type;
    using size_type = uint64_t;
    using ordering_type = VariableOrdering;
    using join_kernel_type = cgd::ltj::join_kernel<cursor_type, ordering_type>;
    using var_to_cursors_type = typename join_kernel_type::var_to_cursors_type;
    using tuple_type = typename join_kernel_type::tuple_type;
    using predicate_map_type = typename compiled_query::predicate_map_type;
    using execution_options = cgd::query::execution_options;
    using completion = cgd::query::completion;

  private:
    std::vector<cursor_type> m_cursors;
    var_to_cursors_type m_var_to_cursors;
    ordering_type m_ordering;
    bool m_is_empty = false;
    size_t m_chunk_size = join_kernel_type::default_chunk_size;
    std::unique_ptr<post_verify_algorithm<index_type, triple_iterator_type>> m_post_verify;
    std::unique_ptr<table_join_algorithm<index_type, triple_iterator_type, VariableOrdering>> m_table_join;

    static var_type checked_variable(uint64_t variable) {
        if (variable > static_cast<uint64_t>(std::numeric_limits<var_type>::max())) {
            throw std::invalid_argument("CRPQ variable identifier does not fit the triple iterator variable type");
        }
        return static_cast<var_type>(variable);
    }

    void register_variable(const cgd::ltj::term_pattern& term, std::size_t cursor_id) {
        if (term.is_variable) {
            m_var_to_cursors[checked_variable(term.value)].push_back(cursor_id);
        }
    }

    join_kernel_type make_join_kernel() {
        return join_kernel_type(m_cursors, m_var_to_cursors, m_ordering, m_is_empty, m_chunk_size);
    }

    template <class Results> completion execute(Results& results, execution_options options) {
        if (m_post_verify) {
            return m_post_verify->join(results, std::move(options));
        }
        if (m_table_join) {
            return m_table_join->join(results, std::move(options));
        }
        cgd::query::execution_context context(std::move(options));
        auto kernel = make_join_kernel();
        kernel.join_filtered(results, context);
        return context.status();
    }

    static std::vector<var_type> initial_variable_order(const compiled_query& plan, index_type& index) {
        std::vector<cgd::ltj::triple_pattern> triples;
        for (const auto& pattern : plan.patterns()) {
            if (const auto* triple = std::get_if<cgd::ltj::triple_pattern>(&pattern)) {
                triples.push_back(*triple);
            }
        }

        std::vector<triple_iterator_type> iterators;
        iterators.reserve(triples.size());
        bool has_empty_triple = false;
        for (const auto& triple : triples) {
            iterators.emplace_back(&triple, &index);
            has_empty_triple = has_empty_triple || iterators.back().is_empty();
        }

        using initial_veo_type =
            cgd::ltj::veo::simple<triple_iterator_type, detail::triple_veo_trait<triple_iterator_type>>;
        typename initial_veo_type::var_to_iterators_type var_iterators;
        for (std::size_t i = 0; i < triples.size(); ++i) {
            const auto register_variable = [&](const cgd::ltj::term_pattern& term) {
                if (term.is_variable) {
                    var_iterators[checked_variable(term.value)].push_back(&iterators[i]);
                }
            };
            register_variable(triples[i].term_s);
            register_variable(triples[i].term_p);
            register_variable(triples[i].term_o);
        }

        std::vector<var_type> triple_order;
        if (has_empty_triple) {
            for (const auto& triple : triples) {
                const auto add_triple_var = [&](const cgd::ltj::term_pattern& term) {
                    if (term.is_variable) {
                        const auto v = checked_variable(term.value);
                        if (std::find(triple_order.begin(), triple_order.end(), v) == triple_order.end()) {
                            triple_order.push_back(v);
                        }
                    }
                };
                add_triple_var(triple.term_s);
                add_triple_var(triple.term_p);
                add_triple_var(triple.term_o);
            }
        } else {
            initial_veo_type triple_ordering(&triples, &iterators, &var_iterators, &index);
            for (std::size_t i = 0; i < triple_ordering.size(); ++i) {
                triple_order.push_back(triple_ordering.next());
            }
        }

        std::vector<var_type> anchored_path_vars;
        for (const auto& pattern : plan.patterns()) {
            if (const auto* path = std::get_if<compiled_path_pattern>(&pattern)) {
                const auto record_anchored = [&](const cgd::ltj::term_pattern& term) {
                    if (term.is_variable) {
                        const auto v = checked_variable(term.value);
                        if (std::find(anchored_path_vars.begin(), anchored_path_vars.end(), v) ==
                            anchored_path_vars.end()) {
                            anchored_path_vars.push_back(v);
                        }
                    }
                };
                if (!path->term_s.is_variable && path->term_o.is_variable) {
                    record_anchored(path->term_o);
                } else if (path->term_s.is_variable && !path->term_o.is_variable) {
                    record_anchored(path->term_s);
                }
            }
        }

        std::vector<var_type> constant_triple_vars;
        for (const auto& triple : triples) {
            if (!triple.term_s.is_variable || !triple.term_o.is_variable) {
                const auto record_const = [&](const cgd::ltj::term_pattern& term) {
                    if (term.is_variable) {
                        const auto v = checked_variable(term.value);
                        if (std::find(constant_triple_vars.begin(), constant_triple_vars.end(), v) ==
                            constant_triple_vars.end()) {
                            constant_triple_vars.push_back(v);
                        }
                    }
                };
                record_const(triple.term_s);
                record_const(triple.term_o);
            }
        }

        std::vector<var_type> variables;
        variables.reserve(plan.variables().size());

        auto add_var = [&](var_type v) {
            if (std::find(variables.begin(), variables.end(), v) == variables.end()) {
                variables.push_back(v);
            }
        };

        const auto is_anchored = [&](var_type v) {
            return std::find(anchored_path_vars.begin(), anchored_path_vars.end(), v) != anchored_path_vars.end();
        };
        const auto has_constant = [&](var_type v) {
            return std::find(constant_triple_vars.begin(), constant_triple_vars.end(), v) != constant_triple_vars.end();
        };

        // Step 1: Selectively prioritize the primary grounded anchor (constant
        // triple or anchored path).  Constant triples are detected by checking
        // whether subject or object are constants — predicates are excluded
        // because they are always bound as constants in the index lookup and do
        // not provide the same selectivity signal for the anchor heuristic.
        for (const auto v : triple_order) {
            if (var_iterators[v].size() > 1 && has_constant(v)) {
                add_var(v);
                break;
            }
        }
        if (variables.empty()) {
            for (const auto v : triple_order) {
                if (has_constant(v)) {
                    add_var(v);
                    break;
                }
            }
        }
        if (variables.empty()) {
            for (const auto v : triple_order) {
                if (var_iterators[v].size() > 1 && is_anchored(v)) {
                    add_var(v);
                    break;
                }
            }
        }
        if (variables.empty()) {
            for (const auto v : triple_order) {
                if (is_anchored(v)) {
                    add_var(v);
                    break;
                }
            }
        }
        if (variables.empty() && triple_order.empty() && !anchored_path_vars.empty()) {
            add_var(anchored_path_vars.front());
        }

        // Step 2: Core join variables (n_triples > 1) in topological triple_order
        for (const auto v : triple_order) {
            if (var_iterators[v].size() > 1) {
                add_var(v);
            }
        }

        // Step 3: Lonely leaf variables (n_triples == 1) in topological triple_order
        for (const auto v : triple_order) {
            if (var_iterators[v].size() == 1) {
                add_var(v);
            }
        }

        // Step 4: Cartesian / Path-only variables (n_triples == 0)
        for (const auto& pattern : plan.patterns()) {
            if (const auto* path = std::get_if<compiled_path_pattern>(&pattern)) {
                if (path->term_s.is_variable) {
                    add_var(checked_variable(path->term_s.value));
                }
                if (path->term_o.is_variable) {
                    add_var(checked_variable(path->term_o.value));
                }
            }
        }
        return variables;
    }

    template <class Ordering>
    Ordering make_ordering(const compiled_query& plan, index_type& index) {
        if constexpr (std::is_constructible_v<Ordering, const compiled_query*, std::vector<cursor_type>*,
                                              const var_to_cursors_type*, index_type*>) {
            return Ordering(&plan, &m_cursors, &m_var_to_cursors, &index);
        } else if constexpr (std::is_constructible_v<Ordering, std::vector<var_type>>) {
            return Ordering(initial_variable_order(plan, index));
        } else {
            return Ordering{};
        }
    }

    void rebind_ordering() {
        if (m_post_verify || m_table_join) {
            return;
        }
        if constexpr (requires { m_ordering.rebind(&m_cursors, &m_var_to_cursors); }) {
            m_ordering.rebind(&m_cursors, &m_var_to_cursors);
        }
    }

    void build(compiled_query&& plan, index_type& index,
               cgd::rpq::evaluation rpq_evaluation = cgd::rpq::evaluation::nodewise,
               cgd::rpq::reachability_mode reachability = cgd::rpq::reachability_mode::unidirectional,
               execution_strategy strategy = execution_strategy::streaming) {
        static_assert(std::is_same_v<index_type, typename triple_iterator_type::index_scheme_type>,
                      "CRPQ index and triple iterator index types must match");

        if (strategy == execution_strategy::post_verify) {
            m_post_verify = std::make_unique<post_verify_algorithm<index_type, triple_iterator_type>>(
                std::move(plan), index, rpq_evaluation, reachability);
            return;
        }

        if (strategy == execution_strategy::table_join) {
            m_table_join = std::make_unique<table_join_algorithm<index_type, triple_iterator_type, VariableOrdering>>(
                std::move(plan), index, rpq_evaluation, reachability);
            return;
        }

        m_cursors.reserve(plan.patterns().size());
        for (auto& pattern : plan.patterns()) {
            const auto cursor_id = m_cursors.size();
            if (auto* triple = std::get_if<cgd::ltj::triple_pattern>(&pattern)) {
                m_cursors.emplace_back(*triple, index);
                register_variable(triple->term_s, cursor_id);
                register_variable(triple->term_p, cursor_id);
                register_variable(triple->term_o, cursor_id);
            } else {
                auto& path = std::get<compiled_path_pattern>(pattern);
                const auto subject = path.term_s;
                const auto object = path.term_o;

                m_cursors.emplace_back(std::move(path), index, rpq_evaluation, reachability);

                register_variable(subject, cursor_id);
                if (!subject.is_variable || !object.is_variable || subject.value != object.value) {
                    register_variable(object, cursor_id);
                }
            }

            if (m_cursors.back().is_empty()) {
                m_is_empty = true;
                return;
            }
        }

        m_ordering = make_ordering<ordering_type>(plan, index);
    }

  public:
    algorithm(const query& source, index_type& index, const predicate_map_type& predicates,
              cgd::rpq::evaluation rpq_evaluation = cgd::rpq::evaluation::nodewise,
              cgd::rpq::reachability_mode reachability = cgd::rpq::reachability_mode::unidirectional)
        : algorithm(compiled_query(source, predicates, cgd::rpq::detail::index_predicate_count(index)), index,
                    rpq_evaluation, reachability) {}

    algorithm(compiled_query&& plan, index_type& index,
              cgd::rpq::evaluation rpq_evaluation = cgd::rpq::evaluation::nodewise,
              cgd::rpq::reachability_mode reachability = cgd::rpq::reachability_mode::unidirectional) {
        build(std::move(plan), index, rpq_evaluation, reachability);
    }

    algorithm(const query& source, index_type& index, const predicate_map_type& predicates,
              execution_strategy strategy,
              cgd::rpq::evaluation rpq_evaluation = cgd::rpq::evaluation::nodewise,
              cgd::rpq::reachability_mode reachability = cgd::rpq::reachability_mode::unidirectional)
        : algorithm(compiled_query(source, predicates, cgd::rpq::detail::index_predicate_count(index)), index,
                    strategy, rpq_evaluation, reachability) {}

    algorithm(compiled_query&& plan, index_type& index,
              execution_strategy strategy,
              cgd::rpq::evaluation rpq_evaluation = cgd::rpq::evaluation::nodewise,
              cgd::rpq::reachability_mode reachability = cgd::rpq::reachability_mode::unidirectional) {
        build(std::move(plan), index, rpq_evaluation, reachability, strategy);
    }

    algorithm(const query& source, index_type& index, const predicate_map_type& predicates,
              path_evaluation,
              cgd::rpq::evaluation rpq_evaluation = cgd::rpq::evaluation::nodewise,
              cgd::rpq::reachability_mode reachability = cgd::rpq::reachability_mode::unidirectional)
        : algorithm(source, index, predicates, rpq_evaluation, reachability) {}

    algorithm(compiled_query&& plan, index_type& index, path_evaluation,
              cgd::rpq::evaluation rpq_evaluation = cgd::rpq::evaluation::nodewise,
              cgd::rpq::reachability_mode reachability = cgd::rpq::reachability_mode::unidirectional)
        : algorithm(std::move(plan), index, rpq_evaluation, reachability) {}

    algorithm(const algorithm&) = delete;
    algorithm& operator=(const algorithm&) = delete;

    algorithm(algorithm&& other) noexcept
        : m_cursors(std::move(other.m_cursors)),
          m_var_to_cursors(std::move(other.m_var_to_cursors)),
          m_ordering(std::move(other.m_ordering)),
          m_is_empty(other.m_is_empty),
          m_chunk_size(other.m_chunk_size),
          m_post_verify(std::move(other.m_post_verify)),
          m_table_join(std::move(other.m_table_join)) {
        rebind_ordering();
    }

    algorithm& operator=(algorithm&& other) noexcept {
        if (this != &other) {
            m_cursors = std::move(other.m_cursors);
            m_var_to_cursors = std::move(other.m_var_to_cursors);
            m_ordering = std::move(other.m_ordering);
            m_is_empty = other.m_is_empty;
            m_chunk_size = other.m_chunk_size;
            m_post_verify = std::move(other.m_post_verify);
            m_table_join = std::move(other.m_table_join);
            rebind_ordering();
        }
        return *this;
    }

    template <class Results>
    completion join(Results& results, size_type limit_results = 0, size_type timeout_seconds = 0) {
        return execute(results, execution_options::with_timeout(limit_results, timeout_seconds));
    }

    template <class Results> completion join(Results& results, execution_options options) {
        return execute(results, std::move(options));
    }

    template <class Results>
    completion join_sorted(Results& results, size_type limit_results = 0, size_type timeout_seconds = 0) {
        return join(results, limit_results, timeout_seconds);
    }

    void set_chunk_size(size_t size) {
        m_chunk_size = size;
    }

    size_t chunk_size() const {
        return m_chunk_size;
    }

    void set_materialization_budget(uint64_t budget) {
        if (budget > 0) {
            set_chunk_size(std::min<size_t>(budget, 64));
        }
    }

    uint64_t materialization_budget() const {
        return m_chunk_size;
    }
};

template <class Index, class TripleIterator, uint64_t Depth = 3>
using iring_algorithm = algorithm<Index, TripleIterator, veo::iring<Index, TripleIterator, Depth>>;

template <class Index, class TripleIterator, uint64_t Depth = 3>
using iring_adaptive_algorithm = algorithm<Index, TripleIterator, veo::iring_adaptive<Index, TripleIterator, Depth>>;

} // namespace cgd::crpq

#endif // CGD_CRPQ_ALGORITHM_HPP
