#ifndef CGD_CRPQ_DETAIL_MIXED_CURSOR_HPP
#define CGD_CRPQ_DETAIL_MIXED_CURSOR_HPP

#include <type_traits>
#include <utility>
#include <variant>

#include <cgd/crpq/detail/path_cursor.hpp>
#include <cgd/crpq/detail/table_cursor.hpp>
#include <cgd/crpq/detail/triple_cursor.hpp>

namespace cgd::crpq::detail {

template <class Index, class TripleIterator>
class mixed_cursor : public wm_types_base<triple_cursor<TripleIterator>, triple_cursor<TripleIterator>::has_wm_intersect> {
  public:
    using triple_cursor_type = triple_cursor<TripleIterator>;
    using var_type = typename triple_cursor_type::var_type;
    using value_type = typename triple_cursor_type::value_type;
    using size_type = typename triple_cursor_type::size_type;
    using path_cursor_type = path_cursor<Index, TripleIterator, var_type, value_type>;
    using table_cursor_type = table_cursor<var_type, value_type>;
    static constexpr bool has_wm_intersect = triple_cursor_type::has_wm_intersect;

  private:
    std::variant<triple_cursor_type, path_cursor_type, table_cursor_type> m_cursor;

    template <class Function> decltype(auto) visit(Function&& function) {
        return std::visit(std::forward<Function>(function), m_cursor);
    }

  public:
    mixed_cursor(const cgd::ltj::triple_pattern& pattern, Index& index)
        : m_cursor(std::in_place_type<triple_cursor_type>, pattern, index) {}

    mixed_cursor(table_cursor_type&& table)
        : m_cursor(std::in_place_type<table_cursor_type>, std::move(table)) {}

    mixed_cursor(compiled_path_pattern&& pattern, Index& index,
                 cgd::rpq::evaluation strategy,
                 cgd::rpq::reachability_mode reachability = cgd::rpq::reachability_mode::unidirectional,
                 bool enable_guards = true)
        : m_cursor(std::in_place_type<path_cursor_type>, std::move(pattern), index, strategy,
                   reachability, enable_guards) {}

    bool is_triple() const {
        return std::holds_alternative<triple_cursor_type>(m_cursor);
    }

    const triple_cursor_type* as_triple() const {
        return std::get_if<triple_cursor_type>(&m_cursor);
    }

    triple_cursor_type* as_triple() {
        return std::get_if<triple_cursor_type>(&m_cursor);
    }

    bool is_empty() {
        return visit([](auto& cursor) { return cursor.is_empty(); });
    }

    bool in_last_level() {
        return visit([](auto& cursor) { return cursor.in_last_level(); });
    }

    auto seek_all(var_type variable) {
        return visit([&](auto& cursor) { return cursor.seek_all(variable); });
    }

    template <class Callback>
    bool for_each_seek_all(var_type variable, Callback&& cb) {
        return visit([&](auto& cursor) {
            if constexpr (requires { cursor.for_each_seek_all(variable, cb); }) {
                return cursor.for_each_seek_all(variable, cb);
            } else {
                const auto vals = cursor.seek_all(variable);
                for (const auto v : vals) {
                    if (!cb(v)) return false;
                }
                return true;
            }
        });
    }

    value_type leap(var_type variable) {
        return visit([&](auto& cursor) { return cursor.leap(variable); });
    }

    value_type leap(var_type variable, value_type lower_bound) {
        return visit([&](auto& cursor) { return cursor.leap(variable, lower_bound); });
    }

    value_type leap(var_type variable, cgd::query::execution_context& context) {
        return visit([&](auto& cursor) {
            if constexpr (requires { cursor.leap(variable, context); }) {
                return cursor.leap(variable, context);
            } else {
                return cursor.leap(variable);
            }
        });
    }

    value_type leap(var_type variable, value_type lower_bound, cgd::query::execution_context& context) {
        return visit([&](auto& cursor) {
            if constexpr (requires { cursor.leap(variable, lower_bound, context); }) {
                return cursor.leap(variable, lower_bound, context);
            } else {
                return cursor.leap(variable, lower_bound);
            }
        });
    }

    void leap_done() {
        visit([](auto& cursor) { cursor.leap_done(); });
    }

    void down(var_type variable, value_type value) {
        visit([&](auto& cursor) { cursor.down(variable, value); });
    }

    auto target_bwt_for_down(var_type variable) const requires (has_wm_intersect) {
        if (const auto* tc = as_triple()) {
            return tc->target_bwt_for_down(variable);
        }
        return static_cast<decltype(std::declval<const triple_cursor_type&>().target_bwt_for_down(variable))>(nullptr);
    }

    void down_with_ranks_and_offset(var_type variable, value_type value, uint64_t r_l, uint64_t r_r, uint64_t off)
        requires (has_wm_intersect) {
        if (auto* tc = as_triple()) {
            tc->down_with_ranks_and_offset(variable, value, r_l, r_r, off);
        } else {
            down(variable, value);
        }
    }

    void down_with_ranks(var_type variable, value_type value, uint64_t r_l, uint64_t r_r)
        requires (has_wm_intersect) {
        if (auto* tc = as_triple()) {
            tc->down_with_ranks(variable, value, r_l, r_r);
        } else {
            down(variable, value);
        }
    }

    auto try_get_wm_data(var_type variable) const requires (has_wm_intersect) {
        if (const auto* tc = as_triple()) {
            return tc->try_get_wm_data(variable);
        }
        return typename triple_cursor_type::wm_data_type{nullptr, {1, 0}};
    }

    bool is_backward_compatible(var_type variable) const
        requires (requires(const triple_cursor_type& tc, var_type v) { tc.is_backward_compatible(v); }) {
        if (const auto* tc = as_triple()) {
            return tc->is_backward_compatible(variable);
        }
        return true;
    }

    template <class WM, class WS, class Callback>
    static bool for_each_wm_intersect(const WM* const* wms, const uint64_t* L, const uint64_t* R,
                                      size_t k, WS& ws, Callback&& cb)
        requires (has_wm_intersect) {
        return triple_cursor_type::for_each_wm_intersect(wms, L, R, k, ws, std::forward<Callback>(cb));
    }

    template <class WM, class WS, class Callback>
    static bool for_each_wm_intersect_with_ranks(const WM* const* wms, const uint64_t* L, const uint64_t* R,
                                                 size_t k, WS& ws, Callback&& cb)
        requires (has_wm_intersect) {
        return triple_cursor_type::for_each_wm_intersect_with_ranks(wms, L, R, k, ws, std::forward<Callback>(cb));
    }

    void up(var_type variable) {
        visit([&](auto& cursor) { cursor.up(variable); });
    }

    size_type interval_length(var_type variable) {
        return visit([&](auto& cursor) { return static_cast<size_type>(cursor.interval_length(variable)); });
    }

    size_type weight(var_type variable) {
        return visit([&](auto& cursor) { return static_cast<size_type>(cursor.weight(variable)); });
    }

    uint64_t producer_cost(var_type variable) {
        return visit([&](auto& cursor) { return cursor.producer_cost(variable); });
    }

    value_type next_candidate(var_type variable, bool first, value_type previous,
                              cgd::query::execution_context& context) {
        return visit([&](auto& cursor) { return cursor.next_candidate(variable, first, previous, context); });
    }

    bool supports(var_type variable, value_type candidate, cgd::query::execution_context& context) {
        return visit([&](auto& cursor) { return cursor.supports(variable, candidate, context); });
    }

    void candidate_done(var_type variable) {
        visit([&](auto& cursor) { cursor.candidate_done(variable); });
    }

    bool valid(cgd::query::execution_context& context) {
        return visit([&](auto& cursor) { return cursor.valid(context); });
    }

    bool is_leap_preferred(var_type variable) {
        return visit([&](auto& cursor) { return cursor.is_leap_preferred(variable); });
    }
};

} // namespace cgd::crpq::detail

#endif // CGD_CRPQ_DETAIL_MIXED_CURSOR_HPP
