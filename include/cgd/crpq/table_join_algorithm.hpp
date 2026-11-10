#ifndef CGD_CRPQ_TABLE_JOIN_ALGORITHM_HPP
#define CGD_CRPQ_TABLE_JOIN_ALGORITHM_HPP

#include <algorithm>
#include <limits>
#include <optional>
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
#include <cgd/crpq/query.hpp>
#include <cgd/crpq/veo/adaptive.hpp>
#include <cgd/crpq/veo/simple.hpp>
#include <cgd/ltj/join.hpp>
#include <cgd/ltj/veo/simple.hpp>
#include <cgd/query/execution.hpp>
#include <cgd/rpq/detail/algorithm_common.hpp>

namespace cgd::crpq {

template <class Index, class TripleIterator,
          class VariableOrdering = veo::adaptive<Index, TripleIterator>>
class table_join_algorithm {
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
    index_type* m_index = nullptr;
    std::optional<compiled_query> m_plan;
    cgd::rpq::evaluation m_rpq_evaluation = cgd::rpq::evaluation::nodewise;
    cgd::rpq::reachability_mode m_reachability = cgd::rpq::reachability_mode::unidirectional;
    bool m_built = false;

    std::vector<cursor_type> m_cursors;
    var_to_cursors_type m_var_to_cursors;
    std::optional<ordering_type> m_ordering;
    bool m_is_empty = false;
    size_t m_chunk_size = join_kernel_type::default_chunk_size;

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
        return join_kernel_type(m_cursors, m_var_to_cursors, *m_ordering, m_is_empty, m_chunk_size);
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
            const auto reg_var = [&](const cgd::ltj::term_pattern& term) {
                if (term.is_variable) {
                    var_iterators[checked_variable(term.value)].push_back(&iterators[i]);
                }
            };
            reg_var(triples[i].term_s);
            reg_var(triples[i].term_p);
            reg_var(triples[i].term_o);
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

        for (const auto v : triple_order) {
            if (var_iterators[v].size() > 1) {
                add_var(v);
            }
        }

        for (const auto v : triple_order) {
            if (var_iterators[v].size() == 1) {
                add_var(v);
            }
        }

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
        if (!m_ordering.has_value()) {
            return;
        }
        if constexpr (requires { m_ordering->rebind(&m_cursors, &m_var_to_cursors); }) {
            m_ordering->rebind(&m_cursors, &m_var_to_cursors);
        }
    }

    bool build_cursors(cgd::query::execution_context& context) {
        if (m_built) {
            return !m_is_empty;
        }

        if (context.expired()) {
            context.mark_timed_out();
            m_is_empty = true;
            return false;
        }

        if (!m_plan.has_value()) {
            m_is_empty = true;
            m_built = true;
            return false;
        }

        m_cursors.clear();
        m_var_to_cursors.clear();
        m_cursors.reserve(m_plan->patterns().size());

        for (auto& pattern : m_plan->patterns()) {
            if (context.expired()) {
                context.mark_timed_out();
                m_is_empty = true;
                return false;
            }

            const auto cursor_id = m_cursors.size();
            if (auto* triple = std::get_if<cgd::ltj::triple_pattern>(&pattern)) {
                m_cursors.emplace_back(*triple, *m_index);
                register_variable(triple->term_s, cursor_id);
                register_variable(triple->term_p, cursor_id);
                register_variable(triple->term_o, cursor_id);
            } else {
                auto& path = std::get<compiled_path_pattern>(pattern);
                const auto subject = path.term_s;
                const auto object = path.term_o;

                // Build compact bitvector select table with deadline context
                auto table = detail::table_cursor<var_type, value_type>::build(
                    std::move(path), *m_index, m_rpq_evaluation, m_reachability, &context);

                if (context.expired()) {
                    context.mark_timed_out();
                    m_is_empty = true;
                    return false;
                }

                if (table.is_empty()) {
                    m_is_empty = true;
                    m_built = true;
                    return true;
                }

                // If ground path is satisfied, it doesn't need to bind any variable
                if (!subject.is_variable && !object.is_variable) {
                    continue;
                }

                m_cursors.emplace_back(std::move(table));
                register_variable(subject, cursor_id);
                if (!subject.is_variable || !object.is_variable || subject.value != object.value) {
                    register_variable(object, cursor_id);
                }
            }

            if (!m_cursors.empty() && m_cursors.back().is_empty()) {
                m_is_empty = true;
                m_built = true;
                return true;
            }
        }

        m_ordering.emplace(make_ordering<ordering_type>(*m_plan, *m_index));
        m_built = true;
        return true;
    }

    template <class Results> completion execute(Results& results, execution_options options) {
        cgd::query::execution_context context(std::move(options));
        if (context.expired()) {
            context.mark_timed_out();
            return context.status();
        }

        if (!m_built) {
            build_cursors(context);
            if (context.status() == completion::timed_out || context.expired()) {
                context.mark_timed_out();
                return context.status();
            }
        }

        if (m_is_empty) {
            return context.status();
        }

        auto kernel = make_join_kernel();
        kernel.join_filtered(results, context);
        return context.status();
    }

  public:
    table_join_algorithm(const query& source, index_type& index, const predicate_map_type& predicates,
                         cgd::rpq::evaluation rpq_evaluation = cgd::rpq::evaluation::nodewise,
                         cgd::rpq::reachability_mode reachability = cgd::rpq::reachability_mode::unidirectional)
        : table_join_algorithm(compiled_query(source, predicates, cgd::rpq::detail::index_predicate_count(index)),
                               index, rpq_evaluation, reachability) {}

    table_join_algorithm(compiled_query&& plan, index_type& index,
                         cgd::rpq::evaluation rpq_evaluation = cgd::rpq::evaluation::nodewise,
                         cgd::rpq::reachability_mode reachability = cgd::rpq::reachability_mode::unidirectional)
        : m_index(&index),
          m_plan(std::move(plan)),
          m_rpq_evaluation(rpq_evaluation),
          m_reachability(reachability) {
        static_assert(std::is_same_v<index_type, typename triple_iterator_type::index_scheme_type>,
                      "CRPQ index and triple iterator index types must match");
    }

    table_join_algorithm(const query& source, index_type& index, const predicate_map_type& predicates,
                         path_evaluation,
                         cgd::rpq::evaluation rpq_evaluation = cgd::rpq::evaluation::nodewise,
                         cgd::rpq::reachability_mode reachability = cgd::rpq::reachability_mode::unidirectional)
        : table_join_algorithm(source, index, predicates, rpq_evaluation, reachability) {}

    table_join_algorithm(compiled_query&& plan, index_type& index, path_evaluation,
                         cgd::rpq::evaluation rpq_evaluation = cgd::rpq::evaluation::nodewise,
                         cgd::rpq::reachability_mode reachability = cgd::rpq::reachability_mode::unidirectional)
        : table_join_algorithm(std::move(plan), index, rpq_evaluation, reachability) {}

    table_join_algorithm(const table_join_algorithm&) = delete;
    table_join_algorithm& operator=(const table_join_algorithm&) = delete;

    table_join_algorithm(table_join_algorithm&& other) noexcept
        : m_index(other.m_index),
          m_plan(std::move(other.m_plan)),
          m_rpq_evaluation(other.m_rpq_evaluation),
          m_reachability(other.m_reachability),
          m_built(other.m_built),
          m_cursors(std::move(other.m_cursors)),
          m_var_to_cursors(std::move(other.m_var_to_cursors)),
          m_ordering(std::move(other.m_ordering)),
          m_is_empty(other.m_is_empty),
          m_chunk_size(other.m_chunk_size) {
        if (m_built) {
            rebind_ordering();
        }
    }

    table_join_algorithm& operator=(table_join_algorithm&& other) noexcept {
        if (this != &other) {
            m_index = other.m_index;
            m_plan = std::move(other.m_plan);
            m_rpq_evaluation = other.m_rpq_evaluation;
            m_reachability = other.m_reachability;
            m_built = other.m_built;
            m_cursors = std::move(other.m_cursors);
            m_var_to_cursors = std::move(other.m_var_to_cursors);
            m_ordering = std::move(other.m_ordering);
            m_is_empty = other.m_is_empty;
            m_chunk_size = other.m_chunk_size;
            if (m_built) {
                rebind_ordering();
            }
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
};

} // namespace cgd::crpq

#endif // CGD_CRPQ_TABLE_JOIN_ALGORITHM_HPP