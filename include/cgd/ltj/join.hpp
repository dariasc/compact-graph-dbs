#ifndef CGD_LTJ_JOIN_HPP
#define CGD_LTJ_JOIN_HPP

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <unordered_map>
#include <utility>
#include <vector>

#include <absl/container/inlined_vector.h>

#include <cgd/ltj/cursor.hpp>
#include <cgd/ltj/ordering.hpp>

#ifndef EXPT_TIME_SOL
#define EXPT_TIME_SOL 0
#endif

namespace cgd::ltj {

template <class Cursor, class VariableOrdering> class join_kernel {
  public:
    using cursor_type = Cursor;
    using cursor_traits_type = cursor_traits<cursor_type>;
    using ordering_type = VariableOrdering;
    using ordering_traits_type = ordering_traits<ordering_type>;
    using var_type = typename cursor_traits_type::var_type;
    using value_type = typename cursor_traits_type::value_type;
    using size_type = uint64_t;
    using cursor_id = std::size_t;
    using cursor_ids_type = absl::InlinedVector<cursor_id, 4>;
    using var_to_cursors_type = std::unordered_map<var_type, cursor_ids_type>;
    using tuple_type = std::vector<std::pair<var_type, value_type>>;
    using clock_type = std::chrono::high_resolution_clock;
    using time_point_type = typename clock_type::time_point;
    static constexpr size_t default_chunk_size = 64;

  private:
    std::vector<cursor_type>* m_cursors;
    const var_to_cursors_type* m_var_to_cursors;
    ordering_type* m_ordering;
    bool m_is_empty;
    size_t m_chunk_size = default_chunk_size;

    cursor_type& cursor(cursor_id id) {
        return m_cursors->at(id);
    }

    void finish_seek(const cursor_ids_type& cursor_ids) {
        for (const auto id : cursor_ids) {
            cursor_traits_type::seek_done(cursor(id));
        }
    }

    value_type seek(const cursor_ids_type& cursor_ids, var_type variable) {
        value_type candidate = 0;
        value_type previous = 0;
        size_type cursor_index = 0;
        size_type matches = 0;
        bool has_lower_bound = false;

        while (true) {
            auto& current = cursor(cursor_ids[cursor_index]);
            candidate = has_lower_bound ? cursor_traits_type::seek(current, variable, previous)
                                        : cursor_traits_type::seek(current, variable);
            if (candidate == 0) {
                finish_seek(cursor_ids);
                return 0;
            }

            matches = candidate == previous ? matches + 1 : 1;
            if (matches == cursor_ids.size()) {
                return candidate;
            }

            previous = candidate;
            has_lower_bound = true;
            cursor_index = cursor_index + 1 == cursor_ids.size() ? 0 : cursor_index + 1;
        }
    }

    value_type seek(const cursor_ids_type& cursor_ids, var_type variable, value_type lower_bound) {
        value_type candidate = 0;
        value_type previous = lower_bound;
        size_type cursor_index = 0;
        size_type matches = 0;

        while (true) {
            candidate = cursor_traits_type::seek(cursor(cursor_ids[cursor_index]), variable, previous);
            if (candidate == 0) {
                finish_seek(cursor_ids);
                return 0;
            }

            matches = candidate == previous ? matches + 1 : 1;
            if (matches == cursor_ids.size()) {
                return candidate;
            }

            previous = candidate;
            cursor_index = cursor_index + 1 == cursor_ids.size() ? 0 : cursor_index + 1;
        }
    }

    value_type seek_sorted(const cursor_ids_type& cursor_ids, var_type variable) {
        value_type candidate = cursor_traits_type::seek(cursor(cursor_ids[0]), variable);
        if (candidate == 0) {
            finish_seek(cursor_ids);
            return 0;
        }
        return seek_sorted_after_first(cursor_ids, variable, candidate);
    }

    value_type seek_sorted(const cursor_ids_type& cursor_ids, var_type variable, value_type lower_bound) {
        value_type candidate = cursor_traits_type::seek(cursor(cursor_ids[0]), variable, lower_bound);
        if (candidate == 0) {
            finish_seek(cursor_ids);
            return 0;
        }
        return seek_sorted_after_first(cursor_ids, variable, candidate);
    }

    value_type seek_sorted_after_first(const cursor_ids_type& cursor_ids, var_type variable, value_type candidate) {
        size_type cursor_index = 1;
        size_type matching_cursor = 0;

        while (cursor_index < cursor_ids.size()) {
            if (cursor_index == matching_cursor) {
                ++cursor_index;
                continue;
            }

            const auto next = cursor_traits_type::seek(cursor(cursor_ids[cursor_index]), variable, candidate);
            if (next == 0) {
                finish_seek(cursor_ids);
                return 0;
            }
            if (next == candidate) {
                ++cursor_index;
            } else {
                matching_cursor = cursor_index;
                cursor_index = 0;
            }
            candidate = next;
        }
        return candidate;
    }

    bool expired(time_point_type start, size_type timeout_seconds) const {
        if (timeout_seconds == 0) {
            return false;
        }
        const auto elapsed = std::chrono::duration_cast<std::chrono::seconds>(clock_type::now() - start).count();
        return elapsed > static_cast<int64_t>(timeout_seconds);
    }

    template <bool SortCursors, class Results, class Emit>
    bool search(size_type depth, tuple_type& tuple, Results& results, Emit& emit, time_point_type start,
                size_type limit_results, size_type timeout_seconds) {
        if (expired(start, timeout_seconds)) {
            return false;
        }
        if (limit_results > 0 && results.size() == limit_results) {
            return false;
        }

        if (depth == ordering_traits_type::size(*m_ordering)) {
            emit(results, tuple);
#if EXPT_TIME_SOL
            if (results.size() % 1000 == 0) {
                const auto elapsed =
                    std::chrono::duration_cast<std::chrono::seconds>(clock_type::now() - start).count();
                std::cerr << results.size() << ";" << elapsed << std::endl;
            }
#endif
            return true;
        }

        const var_type variable = ordering_traits_type::next(*m_ordering);
        cursor_ids_type cursor_ids = m_var_to_cursors->at(variable);
        if constexpr (SortCursors) {
            std::sort(cursor_ids.begin(), cursor_ids.end(), [&](cursor_id left, cursor_id right) {
                return cursor_traits_type::estimate(cursor(left), variable) <
                       cursor_traits_type::estimate(cursor(right), variable);
            });
        }

        if (cursor_ids.size() == 1 && cursor_traits_type::in_last_level(cursor(cursor_ids[0]))) {
            const auto candidates = cursor_traits_type::seek_all(cursor(cursor_ids[0]), variable);
            for (const auto candidate : candidates) {
                tuple[depth] = {variable, candidate};
                cursor_traits_type::bind(cursor(cursor_ids[0]), variable, candidate);
                ordering_traits_type::down(*m_ordering);
                const bool complete =
                    search<SortCursors>(depth + 1, tuple, results, emit, start, limit_results, timeout_seconds);
                cursor_traits_type::unbind(cursor(cursor_ids[0]), variable);
                ordering_traits_type::up(*m_ordering);
                if (!complete) {
                    ordering_traits_type::done(*m_ordering);
                    return false;
                }
            }
        } else {
            value_type candidate = SortCursors ? seek_sorted(cursor_ids, variable) : seek(cursor_ids, variable);
            while (candidate != 0) {
                tuple[depth] = {variable, candidate};
                for (const auto id : cursor_ids) {
                    cursor_traits_type::bind(cursor(id), variable, candidate);
                }
                ordering_traits_type::down(*m_ordering);
                const bool complete =
                    search<SortCursors>(depth + 1, tuple, results, emit, start, limit_results, timeout_seconds);
                for (const auto id : cursor_ids) {
                    cursor_traits_type::unbind(cursor(id), variable);
                }
                ordering_traits_type::up(*m_ordering);
                if (!complete) {
                    ordering_traits_type::done(*m_ordering);
                    return false;
                }
                candidate = SortCursors ? seek_sorted(cursor_ids, variable, candidate + 1)
                                        : seek(cursor_ids, variable, candidate + 1);
            }
        }

        ordering_traits_type::done(*m_ordering);
        return true;
    }

    template <bool SortCursors, class Results, class Emit>
    void run(Results& results, Emit emit, size_type limit_results, size_type timeout_seconds) {
        if (m_is_empty) {
            return;
        }
        tuple_type tuple(ordering_traits_type::size(*m_ordering));
        search<SortCursors>(0, tuple, results, emit, clock_type::now(), limit_results, timeout_seconds);
    }

    template <class Results, class Emit>
    bool search_filtered(size_type depth, tuple_type& tuple, Results& results, Emit& emit,
                         cgd::query::execution_context& context) {
        if (context.should_stop(results.size())) {
            return false;
        }
        if (depth == ordering_traits_type::size(*m_ordering)) {
            emit(results, tuple);
            return !context.should_stop(results.size());
        }

        const var_type variable = ordering_traits_type::next(*m_ordering);
        const auto& cursor_ids = m_var_to_cursors->at(variable);

        cursor_id chunk_producer = std::numeric_limits<cursor_id>::max();
        uint64_t min_producer_cost = std::numeric_limits<uint64_t>::max();
        cursor_id min_producer_id = cursor_ids[0];

        for (const auto id : cursor_ids) {
            const auto cost = cursor_traits_type::producer_cost(cursor(id), variable);
            if (cost < min_producer_cost) {
                min_producer_cost = cost;
                min_producer_id = id;
            }
        }

        const bool is_min_chunked = cursor_traits_type::is_chunked(cursor(min_producer_id), variable);

        cursor_ids_type leap_cursors;
        cursor_ids_type filter_cursors;
        for (const auto id : cursor_ids) {
            if (id == min_producer_id && is_min_chunked) {
                continue;
            }
            if (cursor_traits_type::is_leap_preferred(cursor(id), variable)) {
                leap_cursors.push_back(id);
            } else {
                filter_cursors.push_back(id);
            }
        }

        if (is_min_chunked && !leap_cursors.empty()) {
            chunk_producer = min_producer_id;
        } else if (is_min_chunked) {
            // When there are no leap cursors to gallop against, stream directly
            // via next_candidate instead of buffering into sorted chunks.
            filter_cursors.clear();
            for (const auto id : cursor_ids) {
                if (id != min_producer_id) {
                    filter_cursors.push_back(id);
                }
            }
        }

        if (leap_cursors.size() >= 2) {
            std::sort(leap_cursors.begin(), leap_cursors.end(), [&](cursor_id left, cursor_id right) {
                return cursor_traits_type::estimate(cursor(left), variable) <
                       cursor_traits_type::estimate(cursor(right), variable);
            });
        }

        if (chunk_producer != std::numeric_limits<cursor_id>::max()) {
            std::vector<value_type> chunk;
            chunk.reserve(m_chunk_size);
            while (cursor_traits_type::next_chunk(cursor(chunk_producer), variable, chunk, m_chunk_size, context)) {
                if (context.should_stop(results.size())) {
                    break;
                }
                if (!leap_cursors.empty()) {
                    size_t idx = 0;
                    value_type candidate = chunk[idx];
                    while (idx < chunk.size() && candidate != 0) {
                        if (context.should_stop(results.size())) {
                            break;
                        }
                        const auto next = seek_sorted(leap_cursors, variable, candidate);
                        if (next == 0) {
                            break;
                        }
                        if (next == candidate) {
                            bool supported = true;
                            for (const auto fid : filter_cursors) {
                                if (!cursor_traits_type::supports(cursor(fid), variable, candidate, context)) {
                                    supported = false;
                                    break;
                                }
                            }
                            if (context.should_stop(results.size())) {
                                break;
                            }
                            if (supported) {
                                tuple[depth] = {variable, candidate};
                                for (const auto id : cursor_ids) {
                                    cursor_traits_type::bind(cursor(id), variable, candidate);
                                }
                                ordering_traits_type::down(*m_ordering);
                                const bool complete = search_filtered(depth + 1, tuple, results, emit, context);
                                for (const auto id : cursor_ids) {
                                    cursor_traits_type::unbind(cursor(id), variable);
                                }
                                ordering_traits_type::up(*m_ordering);
                                if (!complete) {
                                    finish_seek(leap_cursors);
                                    cursor_traits_type::chunk_done(cursor(chunk_producer), variable);
                                    ordering_traits_type::done(*m_ordering);
                                    return false;
                                }
                            }
                            ++idx;
                            if (idx >= chunk.size()) {
                                break;
                            }
                            candidate = chunk[idx];
                        } else {
                            const auto it = std::lower_bound(chunk.begin() + idx, chunk.end(), next);
                            if (it == chunk.end()) {
                                break;
                            }
                            idx = std::distance(chunk.begin(), it);
                            candidate = *it;
                        }
                    }
                    finish_seek(leap_cursors);
                } else {
                    for (const auto candidate : chunk) {
                        if (context.should_stop(results.size())) {
                            break;
                        }
                        bool supported = true;
                        for (const auto fid : filter_cursors) {
                            if (!cursor_traits_type::supports(cursor(fid), variable, candidate, context)) {
                                supported = false;
                                break;
                            }
                        }
                        if (context.should_stop(results.size())) {
                            break;
                        }
                        if (supported) {
                            tuple[depth] = {variable, candidate};
                            for (const auto id : cursor_ids) {
                                cursor_traits_type::bind(cursor(id), variable, candidate);
                            }
                            ordering_traits_type::down(*m_ordering);
                            const bool complete = search_filtered(depth + 1, tuple, results, emit, context);
                            for (const auto id : cursor_ids) {
                                cursor_traits_type::unbind(cursor(id), variable);
                            }
                            ordering_traits_type::up(*m_ordering);
                            if (!complete) {
                                cursor_traits_type::chunk_done(cursor(chunk_producer), variable);
                                ordering_traits_type::done(*m_ordering);
                                return false;
                            }
                        }
                    }
                }
            }
            cursor_traits_type::chunk_done(cursor(chunk_producer), variable);
        } else if (leap_cursors.size() >= 2) {
            value_type candidate = seek_sorted(leap_cursors, variable);
            while (candidate != 0) {
                if (context.should_stop(results.size())) {
                    break;
                }

                bool supported = true;
                for (const auto id : filter_cursors) {
                    if (!cursor_traits_type::supports(cursor(id), variable, candidate, context)) {
                        supported = false;
                        break;
                    }
                }
                if (context.should_stop(results.size())) {
                    break;
                }
                if (supported) {
                    tuple[depth] = {variable, candidate};
                    for (const auto id : cursor_ids) {
                        cursor_traits_type::bind(cursor(id), variable, candidate);
                    }
                    ordering_traits_type::down(*m_ordering);
                    const bool complete = search_filtered(depth + 1, tuple, results, emit, context);
                    for (const auto id : cursor_ids) {
                        cursor_traits_type::unbind(cursor(id), variable);
                    }
                    ordering_traits_type::up(*m_ordering);
                    if (!complete) {
                        finish_seek(leap_cursors);
                        ordering_traits_type::done(*m_ordering);
                        return false;
                    }
                }
                candidate = seek_sorted(leap_cursors, variable, candidate + 1);
            }
            finish_seek(leap_cursors);
        } else {
            const auto producer = min_producer_id;

            bool first = true;
            value_type previous = 0;
            while (true) {
                const auto candidate =
                    cursor_traits_type::next_candidate(cursor(producer), variable, first, previous, context);
                first = false;
                if (candidate == 0 || context.should_stop(results.size())) {
                    break;
                }
                previous = candidate;

                bool supported = true;
                for (const auto id : cursor_ids) {
                    if (id != producer && !cursor_traits_type::supports(cursor(id), variable, candidate, context)) {
                        supported = false;
                        break;
                    }
                }
                if (context.should_stop(results.size())) {
                    break;
                }
                if (!supported) {
                    continue;
                }

                tuple[depth] = {variable, candidate};
                for (const auto id : cursor_ids) {
                    cursor_traits_type::bind(cursor(id), variable, candidate);
                }
                ordering_traits_type::down(*m_ordering);
                const bool complete = search_filtered(depth + 1, tuple, results, emit, context);
                for (const auto id : cursor_ids) {
                    cursor_traits_type::unbind(cursor(id), variable);
                }
                ordering_traits_type::up(*m_ordering);
                if (!complete) {
                    cursor_traits_type::candidate_done(cursor(producer), variable);
                    ordering_traits_type::done(*m_ordering);
                    return false;
                }
            }
            cursor_traits_type::candidate_done(cursor(producer), variable);
        }

        ordering_traits_type::done(*m_ordering);
        return !context.should_stop(results.size());
    }

    template <class Results, class Emit>
    void run_filtered(Results& results, Emit emit, cgd::query::execution_context& context) {
        if (m_is_empty) {
            return;
        }
        for (auto& current : *m_cursors) {
            if (!cursor_traits_type::valid(current, context) || context.expired()) {
                return;
            }
        }
        tuple_type tuple(ordering_traits_type::size(*m_ordering));
        search_filtered(0, tuple, results, emit, context);
    }

  public:
    join_kernel(std::vector<cursor_type>& cursors, const var_to_cursors_type& var_to_cursors, ordering_type& ordering,
                bool is_empty = false, size_t chunk_size = default_chunk_size)
        : m_cursors(&cursors), m_var_to_cursors(&var_to_cursors), m_ordering(&ordering), m_is_empty(is_empty),
          m_chunk_size(chunk_size) {}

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

    template <class Results> void join(Results& results, size_type limit_results = 0, size_type timeout_seconds = 0) {
        run<false>(
            results, [](Results& output, tuple_type& tuple) { output.add(tuple); }, limit_results, timeout_seconds);
    }

    template <class Results>
    void join_sorted(Results& results, size_type limit_results = 0, size_type timeout_seconds = 0) {
        run<true>(
            results, [](Results& output, tuple_type& tuple) { output.add(tuple); }, limit_results, timeout_seconds);
    }

    template <class Results, class Emit>
    void join_with(Results& results, Emit emit, size_type limit_results = 0, size_type timeout_seconds = 0) {
        run<false>(results, std::move(emit), limit_results, timeout_seconds);
    }

    template <class Results> void join_filtered(Results& results, cgd::query::execution_context& context) {
        run_filtered(results, [](Results& output, tuple_type& tuple) { output.add(tuple); }, context);
    }
};

} // namespace cgd::ltj

#endif // CGD_LTJ_JOIN_HPP
