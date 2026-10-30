#ifndef CGD_CRPQ_DETAIL_TRIPLE_CURSOR_HPP
#define CGD_CRPQ_DETAIL_TRIPLE_CURSOR_HPP

#include <memory>
#include <utility>

#include <cgd/ltj/triple_pattern.hpp>
#include <cgd/query/execution.hpp>
#include <cgd/core/filter.hpp>

namespace cgd::crpq::detail {

template <class Iterator> class triple_cursor {
  public:
    using iterator_type = Iterator;
    using var_type = typename iterator_type::var_type;
    using value_type = typename iterator_type::value_type;
    using size_type = typename iterator_type::size_type;
    using index_type = typename iterator_type::index_scheme_type;

  private:
    std::shared_ptr<const cgd::ltj::triple_pattern> m_pattern;
    iterator_type m_iterator;
    index_type* m_index = nullptr;
    value_type m_bound_s = 0;
    value_type m_bound_p = 0;
    value_type m_bound_o = 0;

  public:
    triple_cursor(const cgd::ltj::triple_pattern& pattern, index_type& index)
        : m_pattern(std::make_shared<const cgd::ltj::triple_pattern>(pattern)),
          m_iterator(m_pattern.get(), &index),
          m_index(&index) {}

    bool is_empty() {
        return m_iterator.is_empty();
    }

    bool in_last_level() {
        return m_iterator.in_last_level();
    }

    auto seek_all(var_type variable) {
        return m_iterator.seek_all(variable);
    }

    template <class Func>
    void for_each_candidate(var_type variable, Func&& func) {
        if constexpr (requires { m_iterator.for_each_candidate(variable, func); }) {
            m_iterator.for_each_candidate(variable, std::forward<Func>(func));
        } else {
            const auto candidates = m_iterator.seek_all(variable);
            for (const auto candidate : candidates) {
                if (!func(candidate)) {
                    break;
                }
            }
        }
    }

    value_type leap(var_type variable) {
        return m_iterator.leap(variable);
    }

    value_type leap(var_type variable, value_type lower_bound) {
        return m_iterator.leap(variable, lower_bound);
    }

    void leap_done() {
        m_iterator.leap_done();
    }

    void down(var_type variable, value_type value) {
        if constexpr (has_spo_filter_v<index_type> || has_sp_filter_v<index_type> ||
                      has_po_filter_v<index_type> || has_so_filter_v<index_type>) {
            if (m_pattern->term_s.is_variable && static_cast<var_type>(m_pattern->term_s.value) == variable) m_bound_s = value;
            if (m_pattern->term_p.is_variable && static_cast<var_type>(m_pattern->term_p.value) == variable) m_bound_p = value;
            if (m_pattern->term_o.is_variable && static_cast<var_type>(m_pattern->term_o.value) == variable) m_bound_o = value;
        }
        m_iterator.down(variable, value);
    }

    void up(var_type variable) {
        if constexpr (has_spo_filter_v<index_type> || has_sp_filter_v<index_type> ||
                      has_po_filter_v<index_type> || has_so_filter_v<index_type>) {
            if (m_pattern->term_s.is_variable && static_cast<var_type>(m_pattern->term_s.value) == variable) m_bound_s = 0;
            if (m_pattern->term_p.is_variable && static_cast<var_type>(m_pattern->term_p.value) == variable) m_bound_p = 0;
            if (m_pattern->term_o.is_variable && static_cast<var_type>(m_pattern->term_o.value) == variable) m_bound_o = 0;
        }
        m_iterator.up(variable);
    }

    size_type interval_length(var_type variable) {
        return m_iterator.interval_length(variable);
    }

    uint64_t producer_cost(var_type variable) {
        return std::max<uint64_t>(1, m_iterator.interval_length(variable));
    }

    value_type next_candidate(var_type variable, bool first, value_type previous, cgd::query::execution_context&) {
        return first ? m_iterator.leap(variable) : m_iterator.leap(variable, previous + 1);
    }

    bool filter_rejects(var_type variable, value_type candidate) const {
        if constexpr (has_spo_filter_v<index_type> || has_sp_filter_v<index_type> ||
                      has_po_filter_v<index_type> || has_so_filter_v<index_type>) {
            const uint64_t s = m_pattern->term_s.is_variable ? (static_cast<var_type>(m_pattern->term_s.value) == variable ? candidate : m_bound_s) : m_pattern->term_s.value;
            const uint64_t p = m_pattern->term_p.is_variable ? (static_cast<var_type>(m_pattern->term_p.value) == variable ? candidate : m_bound_p) : m_pattern->term_p.value;
            const uint64_t o = m_pattern->term_o.is_variable ? (static_cast<var_type>(m_pattern->term_o.value) == variable ? candidate : m_bound_o) : m_pattern->term_o.value;

            if constexpr (has_spo_filter_v<index_type>) {
                if (s != 0 && p != 0 && o != 0) {
                    if (!m_index->filter_spo().empty() && m_index->filter_spo().is_predicate_covered(p) &&
                        !m_index->filter_spo().contains3(s, p, o)) {
                        return true;
                    }
                }
            }
            if constexpr (has_sp_filter_v<index_type>) {
                if (s != 0 && p != 0) {
                    if (!m_index->filter_sp().empty() && m_index->filter_sp().is_predicate_covered(p) &&
                        !m_index->filter_sp().contains2(s, p)) {
                        return true;
                    }
                }
            }
            if constexpr (has_po_filter_v<index_type>) {
                if (p != 0 && o != 0) {
                    if (!m_index->filter_po().empty() && m_index->filter_po().is_predicate_covered(p) &&
                        !m_index->filter_po().contains2(p, o)) {
                        return true;
                    }
                }
            }
            if constexpr (has_so_filter_v<index_type>) {
                if (s != 0 && o != 0) {
                    if (!m_index->filter_so().empty() &&
                        (p == 0 || m_index->filter_so().is_predicate_covered(p)) &&
                        !m_index->filter_so().contains2(s, o)) {
                        return true;
                    }
                }
            }
        }
        return false;
    }

    bool supports(var_type variable, value_type candidate, cgd::query::execution_context&) {
        if (filter_rejects(variable, candidate)) {
            return false;
        }
        const bool supported = m_iterator.leap(variable, candidate) == candidate;
        m_iterator.leap_done();
        return supported;
    }

    void candidate_done(var_type) {
        m_iterator.leap_done();
    }

    bool valid(cgd::query::execution_context&) {
        return !m_iterator.is_empty();
    }

    bool has_active_filter(var_type variable) const {
        if constexpr (has_spo_filter_v<index_type> || has_sp_filter_v<index_type> ||
                      has_po_filter_v<index_type> || has_so_filter_v<index_type>) {
            const uint64_t s = m_pattern->term_s.is_variable ? (static_cast<var_type>(m_pattern->term_s.value) == variable ? 1 : m_bound_s) : m_pattern->term_s.value;
            const uint64_t p = m_pattern->term_p.is_variable ? (static_cast<var_type>(m_pattern->term_p.value) == variable ? 1 : m_bound_p) : m_pattern->term_p.value;
            const uint64_t o = m_pattern->term_o.is_variable ? (static_cast<var_type>(m_pattern->term_o.value) == variable ? 1 : m_bound_o) : m_pattern->term_o.value;

            if constexpr (has_spo_filter_v<index_type>) {
                if (s != 0 && p != 0 && o != 0) {
                    if (!m_index->filter_spo().empty() && m_index->filter_spo().is_predicate_covered(p)) {
                        return true;
                    }
                }
            }
            if constexpr (has_sp_filter_v<index_type>) {
                if (s != 0 && p != 0) {
                    if (!m_index->filter_sp().empty() && m_index->filter_sp().is_predicate_covered(p)) {
                        return true;
                    }
                }
            }
            if constexpr (has_po_filter_v<index_type>) {
                if (p != 0 && o != 0) {
                    if (!m_index->filter_po().empty() && m_index->filter_po().is_predicate_covered(p)) {
                        return true;
                    }
                }
            }
            if constexpr (has_so_filter_v<index_type>) {
                if (s != 0 && o != 0) {
                    if (!m_index->filter_so().empty() &&
                        (p == 0 || m_index->filter_so().is_predicate_covered(p))) {
                        return true;
                    }
                }
            }
        }
        return false;
    }

    bool is_leap_preferred(var_type) const {
        return true;
    }
};

} // namespace cgd::crpq::detail

#endif // CGD_CRPQ_DETAIL_TRIPLE_CURSOR_HPP
