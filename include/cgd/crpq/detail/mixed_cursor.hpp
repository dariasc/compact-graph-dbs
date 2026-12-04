#ifndef CGD_CRPQ_DETAIL_MIXED_CURSOR_HPP
#define CGD_CRPQ_DETAIL_MIXED_CURSOR_HPP

#include <type_traits>
#include <utility>
#include <variant>

#include <cgd/crpq/detail/path_cursor.hpp>
#include <cgd/crpq/detail/table_cursor.hpp>
#include <cgd/crpq/detail/triple_cursor.hpp>

namespace cgd::crpq::detail {

template <class Index, class TripleIterator> class mixed_cursor {
  public:
    using triple_cursor_type = triple_cursor<TripleIterator>;
    using var_type = typename triple_cursor_type::var_type;
    using value_type = typename triple_cursor_type::value_type;
    using size_type = typename triple_cursor_type::size_type;
    using path_cursor_type = path_cursor<Index, TripleIterator, var_type, value_type>;
    using table_cursor_type = table_cursor<var_type, value_type>;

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

    void leap_done() {
        visit([](auto& cursor) { cursor.leap_done(); });
    }

    void down(var_type variable, value_type value) {
        visit([&](auto& cursor) { cursor.down(variable, value); });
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
