#ifndef CGD_CRPQ_TABLE_JOIN_ALGORITHM_HPP
#define CGD_CRPQ_TABLE_JOIN_ALGORITHM_HPP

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
#include <cgd/crpq/query.hpp>
#include <cgd/crpq/veo/adaptive.hpp>
#include <cgd/crpq/veo/simple.hpp>
#include <cgd/ltj/join.hpp>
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
    std::vector<cursor_type> m_cursors;
    var_to_cursors_type m_var_to_cursors;
    ordering_type m_ordering;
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
        return join_kernel_type(m_cursors, m_var_to_cursors, m_ordering, m_is_empty, m_chunk_size);
    }

    template <class Results> completion execute(Results& results, execution_options options) {
        cgd::query::execution_context context(std::move(options));
        auto kernel = make_join_kernel();
        kernel.join_filtered(results, context);
        return context.status();
    }

    template <class Ordering>
    Ordering make_ordering(const compiled_query& plan, index_type& index) {
        if constexpr (std::is_constructible_v<Ordering, const compiled_query*, std::vector<cursor_type>*,
                                              const var_to_cursors_type*, index_type*>) {
            return Ordering(&plan, &m_cursors, &m_var_to_cursors, &index);
        } else {
            return Ordering{};
        }
    }

    void rebind_ordering() {
        if constexpr (requires { m_ordering.rebind(&m_cursors, &m_var_to_cursors); }) {
            m_ordering.rebind(&m_cursors, &m_var_to_cursors);
        }
    }

    void build(compiled_query&& plan, index_type& index,
               cgd::rpq::evaluation rpq_evaluation = cgd::rpq::evaluation::nodewise,
               cgd::rpq::reachability_mode reachability = cgd::rpq::reachability_mode::unidirectional) {
        static_assert(std::is_same_v<index_type, typename triple_iterator_type::index_scheme_type>,
                      "CRPQ index and triple iterator index types must match");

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

                // Build compact 2-bitvector select table upfront
                auto table = detail::table_cursor<var_type, value_type>::build(
                    std::move(path), index, rpq_evaluation, reachability);

                if (table.is_empty()) {
                    m_is_empty = true;
                    return;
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

            if (m_cursors.back().is_empty()) {
                m_is_empty = true;
                return;
            }
        }

        m_ordering = make_ordering<ordering_type>(plan, index);
    }

  public:
    table_join_algorithm(const query& source, index_type& index, const predicate_map_type& predicates,
                         cgd::rpq::evaluation rpq_evaluation = cgd::rpq::evaluation::nodewise,
                         cgd::rpq::reachability_mode reachability = cgd::rpq::reachability_mode::unidirectional)
        : table_join_algorithm(compiled_query(source, predicates, cgd::rpq::detail::index_predicate_count(index)),
                               index, rpq_evaluation, reachability) {}

    table_join_algorithm(compiled_query&& plan, index_type& index,
                         cgd::rpq::evaluation rpq_evaluation = cgd::rpq::evaluation::nodewise,
                         cgd::rpq::reachability_mode reachability = cgd::rpq::reachability_mode::unidirectional) {
        build(std::move(plan), index, rpq_evaluation, reachability);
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
        : m_cursors(std::move(other.m_cursors)),
          m_var_to_cursors(std::move(other.m_var_to_cursors)),
          m_ordering(std::move(other.m_ordering)),
          m_is_empty(other.m_is_empty),
          m_chunk_size(other.m_chunk_size) {
        rebind_ordering();
    }

    table_join_algorithm& operator=(table_join_algorithm&& other) noexcept {
        if (this != &other) {
            m_cursors = std::move(other.m_cursors);
            m_var_to_cursors = std::move(other.m_var_to_cursors);
            m_ordering = std::move(other.m_ordering);
            m_is_empty = other.m_is_empty;
            m_chunk_size = other.m_chunk_size;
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
};

} // namespace cgd::crpq

#endif // CGD_CRPQ_TABLE_JOIN_ALGORITHM_HPP
