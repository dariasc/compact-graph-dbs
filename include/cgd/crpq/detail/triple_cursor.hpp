#ifndef CGD_CRPQ_DETAIL_TRIPLE_CURSOR_HPP
#define CGD_CRPQ_DETAIL_TRIPLE_CURSOR_HPP

#include <limits>
#include <memory>
#include <utility>

#include <cgd/crpq/detail/triple_veo_trait.hpp>
#include <cgd/ltj/triple_pattern.hpp>
#include <cgd/query/execution.hpp>

namespace cgd::crpq::detail {

template <class It, bool Enabled> struct wm_types_base {};
template <class It> struct wm_types_base<It, true> {
    using wm_type = typename It::wm_type;
    using wm_data_type = typename It::wm_data_type;
    using wm_intersect_workspace_type = typename It::wm_intersect_workspace_type;
};

template <class Iterator>
class triple_cursor : public wm_types_base<Iterator, requires(Iterator& it, typename Iterator::var_type v) {
                          it.try_get_wm_data(v);
                      }> {
  public:
    using iterator_type = Iterator;
    using var_type = typename iterator_type::var_type;
    using value_type = typename iterator_type::value_type;
    using size_type = typename iterator_type::size_type;
    using index_type = typename iterator_type::index_scheme_type;

    static constexpr bool has_wm_intersect = requires(iterator_type& it, var_type v) {
        it.try_get_wm_data(v);
    };

  private:
    std::shared_ptr<const cgd::ltj::triple_pattern> m_pattern;
    bool m_repeated_so = false;
    bool m_bound_so = false;
    var_type m_so_var = 0;
    var_type m_dummy_o = 0;
    std::shared_ptr<const cgd::ltj::triple_pattern> m_exec_pattern;
    iterator_type m_iterator;

    static std::shared_ptr<const cgd::ltj::triple_pattern> make_exec_pattern(
        const cgd::ltj::triple_pattern& pattern, bool repeated_so, var_type dummy_o) {
        auto copy = std::make_shared<cgd::ltj::triple_pattern>(pattern);
        if (repeated_so) {
            copy->term_o.value = dummy_o;
        }
        return copy;
    }

    static var_type pick_dummy_var(const cgd::ltj::triple_pattern& pattern) {
        const var_type s_var = static_cast<var_type>(pattern.term_s.value);
        const var_type p_var = pattern.p_is_variable() ? static_cast<var_type>(pattern.term_p.value) : s_var;
        for (var_type candidate = std::numeric_limits<var_type>::max();; --candidate) {
            if (candidate != s_var && candidate != p_var) {
                return candidate;
            }
        }
    }

  public:
    triple_cursor(const cgd::ltj::triple_pattern& pattern, index_type& index)
        : m_pattern(std::make_shared<const cgd::ltj::triple_pattern>(pattern)),
          m_repeated_so(pattern.s_is_variable() && pattern.o_is_variable() &&
                        pattern.term_s.value == pattern.term_o.value),
          m_so_var(m_repeated_so ? static_cast<var_type>(pattern.term_s.value) : var_type{}),
          m_dummy_o(m_repeated_so ? pick_dummy_var(pattern) : var_type{}),
          m_exec_pattern(make_exec_pattern(pattern, m_repeated_so, m_dummy_o)),
          m_iterator(m_exec_pattern.get(), &index) {}

    bool is_empty() {
        return m_iterator.is_empty();
    }

    bool in_last_level() {
        if (__builtin_expect(m_repeated_so, 0) && !m_bound_so) {
            return false;
        }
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
        if (__builtin_expect(m_repeated_so && variable == m_so_var, 0)) {
            return leap_repeated(0, false, nullptr);
        }
        return m_iterator.leap(variable);
    }

    value_type leap(var_type variable, value_type lower_bound) {
        if (__builtin_expect(m_repeated_so && variable == m_so_var, 0)) {
            return leap_repeated(lower_bound, true, nullptr);
        }
        return m_iterator.leap(variable, lower_bound);
    }

    value_type leap(var_type variable, cgd::query::execution_context& context) {
        if (__builtin_expect(m_repeated_so && variable == m_so_var, 0)) {
            return leap_repeated(0, false, &context);
        }
        return m_iterator.leap(variable);
    }

    value_type leap(var_type variable, value_type lower_bound, cgd::query::execution_context& context) {
        if (__builtin_expect(m_repeated_so && variable == m_so_var, 0)) {
            return leap_repeated(lower_bound, true, &context);
        }
        return m_iterator.leap(variable, lower_bound);
    }

    void leap_done() {
        m_iterator.leap_done();
    }

    void down(var_type variable, value_type value) {
        if (__builtin_expect(m_repeated_so && variable == m_so_var, 0)) {
            m_iterator.down(m_so_var, value);
            m_iterator.leap(m_dummy_o, value);
            m_iterator.down(m_dummy_o, value);
            m_bound_so = true;
            return;
        }
        m_iterator.down(variable, value);
    }

    auto target_bwt_for_down(var_type variable) const requires (has_wm_intersect) {
        if (__builtin_expect(m_repeated_so && variable == m_so_var, 0)) {
            return static_cast<decltype(m_iterator.target_bwt_for_down(variable))>(nullptr);
        }
        return m_iterator.target_bwt_for_down(variable);
    }

    void down_with_ranks_and_offset(var_type variable, value_type value, uint64_t r_l, uint64_t r_r, uint64_t off)
        requires (has_wm_intersect) {
        if (__builtin_expect(m_repeated_so && variable == m_so_var, 0)) {
            down(variable, value);
            return;
        }
        m_iterator.down_with_ranks_and_offset(variable, value, r_l, r_r, off);
    }

    void down_with_ranks(var_type variable, value_type value, uint64_t r_l, uint64_t r_r)
        requires (has_wm_intersect) {
        if (__builtin_expect(m_repeated_so && variable == m_so_var, 0)) {
            down(variable, value);
            return;
        }
        m_iterator.down_with_ranks(variable, value, r_l, r_r);
    }

    auto try_get_wm_data(var_type variable) const requires (has_wm_intersect) {
        if (__builtin_expect(m_repeated_so && variable == m_so_var, 0)) {
            return typename iterator_type::wm_data_type{nullptr, {1, 0}};
        }
        return m_iterator.try_get_wm_data(variable);
    }

    bool is_backward_compatible(var_type variable) const
        requires (requires(const iterator_type& it, var_type v) { it.is_backward_compatible(v); }) {
        if (__builtin_expect(m_repeated_so && variable == m_so_var, 0)) {
            return false;
        }
        return m_iterator.is_backward_compatible(variable);
    }

    template <class WM, class WS, class Callback>
    static bool for_each_wm_intersect(const WM* const* wms, const uint64_t* L, const uint64_t* R,
                                      size_t k, WS& ws, Callback&& cb)
        requires (has_wm_intersect) {
        return iterator_type::for_each_wm_intersect(wms, L, R, k, ws, std::forward<Callback>(cb));
    }

    template <class WM, class WS, class Callback>
    static bool for_each_wm_intersect_with_ranks(const WM* const* wms, const uint64_t* L, const uint64_t* R,
                                                 size_t k, WS& ws, Callback&& cb)
        requires (has_wm_intersect) {
        return iterator_type::for_each_wm_intersect_with_ranks(wms, L, R, k, ws, std::forward<Callback>(cb));
    }

    void up(var_type variable) {
        if (__builtin_expect(m_repeated_so && variable == m_so_var, 0)) {
            m_iterator.up(m_dummy_o);
            m_iterator.leap_done();
            m_iterator.up(m_so_var);
            m_bound_so = false;
            return;
        }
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
        if (__builtin_expect(m_repeated_so && variable == m_so_var, 0)) {
            return first ? leap(variable) : leap(variable, previous + 1);
        }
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
        if constexpr (requires(const iterator_type& it, var_type v, value_type c) {
                          { it.supports(v, c) } -> std::convertible_to<bool>;
                      }) {
            if (__builtin_expect(m_repeated_so && variable == m_so_var, 0)) {
                if (!m_iterator.supports(variable, candidate)) {
                    return false;
                }
                m_iterator.down(m_so_var, candidate);
                const bool supported = m_iterator.supports(m_dummy_o, candidate);
                m_iterator.up(m_so_var);
                return supported;
            }
            return m_iterator.supports(variable, candidate);
        } else {
            if (__builtin_expect(m_repeated_so && variable == m_so_var, 0)) {
                const bool supported = leap(variable, candidate) == candidate;
                m_iterator.leap_done();
                return supported;
            }
            const bool supported = m_iterator.leap(variable, candidate) == candidate;
            m_iterator.leap_done();
            return supported;
        }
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

  private:
    value_type leap_repeated(value_type lower_bound, bool has_lower_bound, cgd::query::execution_context* context) {
        value_type v = has_lower_bound ? m_iterator.leap(m_so_var, lower_bound) : m_iterator.leap(m_so_var);
        while (v != 0) {
            if (context != nullptr && context->expired()) {
                return 0;
            }
            m_iterator.down(m_so_var, v);
            const value_type match = m_iterator.leap(m_dummy_o, v);
            m_iterator.leap_done();
            m_iterator.up(m_so_var);
            if (match == v) {
                return v;
            }
            v = m_iterator.leap(m_so_var, v + 1);
        }
        return 0;
    }
};

} // namespace cgd::crpq::detail

#endif // CGD_CRPQ_DETAIL_TRIPLE_CURSOR_HPP
