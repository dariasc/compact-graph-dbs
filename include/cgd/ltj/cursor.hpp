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
        return cursor.producer_cost(variable);
    }

    static value_type next_candidate(cursor_type& cursor, var_type variable, bool first, value_type previous,
                                     cgd::query::execution_context& context) {
        return cursor.next_candidate(variable, first, previous, context);
    }

    static bool supports(cursor_type& cursor, var_type variable, value_type candidate,
                         cgd::query::execution_context& context) {
        return cursor.supports(variable, candidate, context);
    }

    static void candidate_done(cursor_type& cursor, var_type variable) {
        cursor.candidate_done(variable);
    }

    static bool valid(cursor_type& cursor, cgd::query::execution_context& context) {
        return cursor.valid(context);
    }

    static bool is_chunked(cursor_type& cursor, var_type variable) {
        if constexpr (requires { cursor.is_chunked(variable); }) {
            return cursor.is_chunked(variable);
        }
        return false;
    }

    static bool next_chunk(cursor_type& cursor, var_type variable, std::vector<value_type>& chunk, size_type chunk_size,
                           cgd::query::execution_context& context) {
        if constexpr (requires { cursor.next_chunk(variable, chunk, chunk_size, context); }) {
            return cursor.next_chunk(variable, chunk, chunk_size, context);
        }
        return false;
    }

    static void chunk_done(cursor_type& cursor, var_type variable) {
        if constexpr (requires { cursor.chunk_done(variable); }) {
            cursor.chunk_done(variable);
        }
    }

    static bool is_leap_preferred(cursor_type& cursor, var_type variable) {
        if constexpr (requires { cursor.is_leap_preferred(variable); }) {
            return cursor.is_leap_preferred(variable);
        }
        return true;
    }

    static bool requires_materialization(cursor_type& cursor, var_type variable) {
        if constexpr (requires { cursor.requires_materialization(variable); }) {
            return cursor.requires_materialization(variable);
        }
        return false;
    }

    static bool try_materialize(cursor_type& cursor, var_type variable, uint64_t budget,
                                cgd::query::execution_context& context) {
        if constexpr (requires { cursor.try_materialize(variable, budget, context); }) {
            return cursor.try_materialize(variable, budget, context);
        }
        return true;
    }

    static void materialize(cursor_type& cursor, var_type variable, cgd::query::execution_context& context) {
        if constexpr (requires { cursor.materialize(variable, context); }) {
            cursor.materialize(variable, context);
        }
    }
};

} // namespace cgd::ltj

#endif // CGD_LTJ_CURSOR_HPP
