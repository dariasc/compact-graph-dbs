#ifndef CGD_LTJ_CURSOR_HPP
#define CGD_LTJ_CURSOR_HPP

#include <cstdint>

#include <cgd/query/execution.hpp>

namespace cgd::ltj {

// Customization point for objects that participate in a variable-at-a-time
// join. Existing LTJ iterators satisfy this default adapter directly. Other
// relations, such as an RPQ-backed cursor, may specialize cursor_traits
// without exposing the iterator-specific vocabulary in their public API.
template <class Cursor> struct cursor_traits {
    using cursor_type = Cursor;
    using var_type = typename cursor_type::var_type;
    using value_type = typename cursor_type::value_type;
    using size_type = typename cursor_type::size_type;

    static bool is_empty(cursor_type& cursor) {
        return cursor.is_empty();
    }

    static bool in_last_level(cursor_type& cursor) {
        return cursor.in_last_level();
    }

    static auto seek_all(cursor_type& cursor, var_type variable) {
        return cursor.seek_all(variable);
    }

    static value_type seek(cursor_type& cursor, var_type variable) {
        return cursor.leap(variable);
    }

    static value_type seek(cursor_type& cursor, var_type variable, value_type lower_bound) {
        return cursor.leap(variable, lower_bound);
    }

    static value_type seek(cursor_type& cursor, var_type variable, cgd::query::execution_context& context) {
        if constexpr (requires { cursor.leap(variable, context); }) {
            return cursor.leap(variable, context);
        }
        return cursor.leap(variable);
    }

    static value_type seek(cursor_type& cursor, var_type variable, value_type lower_bound,
                           cgd::query::execution_context& context) {
        if constexpr (requires { cursor.leap(variable, lower_bound, context); }) {
            return cursor.leap(variable, lower_bound, context);
        }
        return cursor.leap(variable, lower_bound);
    }

    static void seek_done(cursor_type& cursor) {
        cursor.leap_done();
    }

    static void bind(cursor_type& cursor, var_type variable, value_type value) {
        cursor.down(variable, value);
    }

    static void unbind(cursor_type& cursor, var_type variable) {
        cursor.up(variable);
    }

    static size_type estimate(cursor_type& cursor, var_type variable) {
        return cursor.interval_length(variable);
    }

    static size_type weight(cursor_type& cursor, var_type variable) {
        if constexpr (requires { cursor.weight(variable); }) {
            return cursor.weight(variable);
        } else {
            return cursor.interval_length(variable);
        }
    }

    static uint64_t producer_cost(cursor_type& cursor, var_type variable) {
        if constexpr (requires { cursor.producer_cost(variable); }) {
            return cursor.producer_cost(variable);
        }
        return estimate(cursor, variable);
    }

    static value_type next_candidate(cursor_type& cursor, var_type variable, bool first, value_type previous,
                                     cgd::query::execution_context& context) {
        if constexpr (requires { cursor.next_candidate(variable, first, previous, context); }) {
            return cursor.next_candidate(variable, first, previous, context);
        }
        return first ? seek(cursor, variable, context) : seek(cursor, variable, previous + 1, context);
    }

    static bool supports(cursor_type& cursor, var_type variable, value_type candidate,
                         cgd::query::execution_context& context) {
        if constexpr (requires { cursor.supports(variable, candidate, context); }) {
            return cursor.supports(variable, candidate, context);
        }
        return seek(cursor, variable, candidate, context) == candidate;
    }

    static void candidate_done(cursor_type& cursor, var_type variable) {
        if constexpr (requires { cursor.candidate_done(variable); }) {
            cursor.candidate_done(variable);
        } else {
            seek_done(cursor);
        }
    }

    static bool valid(cursor_type& cursor, cgd::query::execution_context& context) {
        if constexpr (requires { cursor.valid(context); }) {
            return cursor.valid(context);
        }
        return !is_empty(cursor);
    }

    static bool is_leap_preferred(cursor_type& cursor, var_type variable) {
        if constexpr (requires { cursor.is_leap_preferred(variable); }) {
            return cursor.is_leap_preferred(variable);
        }
        return true;
    }
};

} // namespace cgd::ltj

#endif // CGD_LTJ_CURSOR_HPP
