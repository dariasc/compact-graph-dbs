#ifndef CGD_CRPQ_DETAIL_TRIPLE_CURSOR_HPP
#define CGD_CRPQ_DETAIL_TRIPLE_CURSOR_HPP

#include <limits>
#include <memory>
#include <utility>

#include <cgd/crpq/detail/triple_veo_trait.hpp>
#include <cgd/ltj/triple_pattern.hpp>
#include <cgd/query/execution.hpp>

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

  public:
    triple_cursor(const cgd::ltj::triple_pattern& pattern, index_type& index)
        : m_pattern(std::make_shared<const cgd::ltj::triple_pattern>(pattern)), m_iterator(m_pattern.get(), &index) {}

    bool is_empty() {
        return m_iterator.is_empty();
    }

    bool in_last_level() {
        return m_iterator.in_last_level();
    }

    auto seek_all(var_type variable) {
        return m_iterator.seek_all(variable);
    }

    template <class Callback>
    bool for_each_seek_all(var_type variable, Callback&& cb) {
        if constexpr (requires { m_iterator.for_each_seek_all(variable, cb); }) {
            return m_iterator.for_each_seek_all(variable, std::forward<Callback>(cb));
        } else {
            const auto vals = m_iterator.seek_all(variable);
            for (const auto v : vals) {
                if (!cb(v)) return false;
            }
            return true;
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
        m_iterator.down(variable, value);
    }

    void up(var_type variable) {
        m_iterator.up(variable);
    }

    size_type weight(var_type variable) {
        using trait = triple_veo_trait<iterator_type>;
        if (m_pattern->s_is_variable() && m_pattern->term_s.value == variable) {
            return trait::subject(m_iterator);
        }
        if (m_pattern->p_is_variable() && m_pattern->term_p.value == variable) {
            return trait::predicate(m_iterator);
        }
        if (m_pattern->o_is_variable() && m_pattern->term_o.value == variable) {
            return trait::object(m_iterator);
        }
        return std::numeric_limits<size_type>::max() / 2;
    }

    size_type interval_length(var_type variable) {
        return m_iterator.interval_length(variable);
    }

    uint64_t producer_cost(var_type variable) {
        return std::max<uint64_t>(1, m_iterator.interval_length(variable));
    }

    value_type next_candidate(var_type variable, bool first, value_type previous, cgd::query::execution_context&) {
        if constexpr (requires(iterator_type& it, var_type v) {
                          it.seek_last(v);
                          it.seek_last_next(v);
                      }) {
            if (m_iterator.in_last_level()) {
                return first ? m_iterator.seek_last(variable) : m_iterator.seek_last_next(variable);
            }
        }
        return first ? m_iterator.leap(variable) : m_iterator.leap(variable, previous + 1);
    }

    bool supports(var_type variable, value_type candidate, cgd::query::execution_context&) {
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

    bool is_leap_preferred(var_type) const {
        return true;
    }

    iterator_type& iterator() {
        return m_iterator;
    }

    const iterator_type& iterator() const {
        return m_iterator;
    }

    const cgd::ltj::triple_pattern& pattern() const {
        return *m_pattern;
    }
};

} // namespace cgd::crpq::detail

#endif // CGD_CRPQ_DETAIL_TRIPLE_CURSOR_HPP
