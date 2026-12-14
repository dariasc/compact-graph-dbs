#ifndef CGD_LTJ_JOIN_HPP
#define CGD_LTJ_JOIN_HPP

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <iostream>
#include <unordered_map>
#include <utility>
#include <vector>

#include <absl/container/inlined_vector.h>

#include <cgd/ltj/cursor.hpp>
#include <cgd/ltj/ordering.hpp>

namespace cgd::ltj {

enum class producer_mode {
    dynamic,
    always_filter,
    always_producer,
};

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

  private:
    std::vector<cursor_type>* m_cursors;
    const var_to_cursors_type* m_var_to_cursors;
    ordering_type* m_ordering;
    bool m_is_empty;
    producer_mode m_producer_mode = producer_mode::dynamic;

    static constexpr bool has_wm_intersect = requires(cursor_type& c, var_type v) {
        c.try_get_wm_data(v);
    };
    struct empty_wm_ws {};
    template <class C, bool Enabled> struct wm_ws_holder {
        using type = empty_wm_ws;
    };
    template <class C> struct wm_ws_holder<C, true> {
        using type = std::deque<typename C::wm_intersect_workspace_type>;
    };
    typename wm_ws_holder<cursor_type, has_wm_intersect>::type m_wm_workspaces;

    cursor_type& cursor(cursor_id id) {
        return m_cursors->at(id);
    }

    void finish_seek(const cursor_ids_type& cursor_ids) {
        for (const auto id : cursor_ids) {
            cursor_traits_type::seek_done(cursor(id));
        }
    }

    value_type seek_sorted(const cursor_ids_type& cursor_ids, var_type variable,
                           cgd::query::execution_context& context) {
        value_type candidate = cursor_traits_type::seek(cursor(cursor_ids[0]), variable, context);
        if (candidate == 0 || context.expired()) {
            finish_seek(cursor_ids);
            return 0;
        }
        return seek_sorted_after_first(cursor_ids, variable, candidate, context);
    }

    value_type seek_sorted(const cursor_ids_type& cursor_ids, var_type variable, value_type lower_bound,
                           cgd::query::execution_context& context) {
        value_type candidate = cursor_traits_type::seek(cursor(cursor_ids[0]), variable, lower_bound, context);
        if (candidate == 0 || context.expired()) {
            finish_seek(cursor_ids);
            return 0;
        }
        return seek_sorted_after_first(cursor_ids, variable, candidate, context);
    }

    value_type seek_sorted_after_first(const cursor_ids_type& cursor_ids, var_type variable, value_type candidate,
                                       cgd::query::execution_context& context) {
        size_type cursor_index = 1;
        size_type matching_cursor = 0;

        while (cursor_index < cursor_ids.size()) {
            if (context.expired()) {
                finish_seek(cursor_ids);
                return 0;
            }
            if (cursor_index == matching_cursor) {
                ++cursor_index;
                continue;
            }

            const auto next = cursor_traits_type::seek(cursor(cursor_ids[cursor_index]), variable, candidate, context);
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

    template <class Results, class Emit>
    bool search(size_type depth, tuple_type& tuple, Results& results, Emit& emit,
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
        const bool is_last_depth = (depth + 1 == ordering_traits_type::size(*m_ordering));

        if (cursor_ids.size() == 1) {
            const cursor_id only_id = cursor_ids[0];
            if (cursor_traits_type::in_last_level(cursor(only_id))) {
                auto handle_candidate = [&](value_type candidate) {
                    tuple[depth] = {variable, candidate};
                    if (is_last_depth) {
                        emit(results, tuple);
                        return !context.should_stop(results.size());
                    }
                    cursor_traits_type::bind(cursor(only_id), variable, candidate);
                    ordering_traits_type::down(*m_ordering);
                    const bool complete = search(depth + 1, tuple, results, emit, context);
                    cursor_traits_type::unbind(cursor(only_id), variable);
                    ordering_traits_type::up(*m_ordering);
                    return complete;
                };
                if constexpr (requires { cursor(only_id).for_each_seek_all(variable, [&](value_type) { return true; }); }) {
                    cursor(only_id).for_each_seek_all(variable, handle_candidate);
                } else {
                    const auto candidates = cursor_traits_type::seek_all(cursor(only_id), variable);
                    for (const auto candidate : candidates) {
                        if (!handle_candidate(candidate)) {
                            break;
                        }
                    }
                }
                ordering_traits_type::done(*m_ordering);
                return !context.should_stop(results.size());
            }
            if (is_last_depth) {
                bool first = true;
                value_type previous = 0;
                while (true) {
                    const auto candidate =
                        cursor_traits_type::next_candidate(cursor(only_id), variable, first, previous, context);
                    first = false;
                    if (candidate == 0 || context.should_stop(results.size())) {
                        break;
                    }
                    previous = candidate;
                    tuple[depth] = {variable, candidate};
                    emit(results, tuple);
                    if (context.should_stop(results.size())) {
                        break;
                    }
                }
                cursor_traits_type::candidate_done(cursor(only_id), variable);
                ordering_traits_type::done(*m_ordering);
                return !context.should_stop(results.size());
            }
            if constexpr (has_wm_intersect) {
                const auto wd = cursor(only_id).try_get_wm_data(variable);
                if (wd.wm_ptr != nullptr && !wd.wm_ptr->empty()) {
                    wd.wm_ptr->for_each_value_in_range_with_ranks(
                        wd.range[0], wd.range[1],
                        [&](value_type candidate, uint64_t r_l, uint64_t r_r) {
                            if (context.should_stop(results.size())) {
                                return false;
                            }
                            tuple[depth] = {variable, candidate};
                            cursor(only_id).down_with_ranks(variable, candidate, r_l, r_r);
                            ordering_traits_type::down(*m_ordering);
                            const bool complete = search(depth + 1, tuple, results, emit, context);
                            cursor_traits_type::unbind(cursor(only_id), variable);
                            ordering_traits_type::up(*m_ordering);
                            return complete && !context.should_stop(results.size());
                        });
                    ordering_traits_type::done(*m_ordering);
                    return !context.should_stop(results.size());
                }
            }
        }

        cursor_ids_type leap_cursors;
        cursor_ids_type filter_cursors;
        for (const auto id : cursor_ids) {
            if (cursor_traits_type::is_leap_preferred(cursor(id), variable)) {
                leap_cursors.push_back(id);
            } else {
                filter_cursors.push_back(id);
            }
        }

        uint64_t min_leap_cost = std::numeric_limits<uint64_t>::max();
        for (const auto id : leap_cursors) {
            min_leap_cost = std::min(min_leap_cost, cursor_traits_type::producer_cost(cursor(id), variable));
        }

        // Filters are tested from most to least selective (lowest estimated cost first),
        // so that candidates are discarded as early and as cheaply as possible.
        uint64_t min_filter_cost = std::numeric_limits<uint64_t>::max();
        if (filter_cursors.size() == 1) {
            min_filter_cost = cursor_traits_type::producer_cost(cursor(filter_cursors[0]), variable);
        } else if (filter_cursors.size() > 1) {
            absl::InlinedVector<std::pair<uint64_t, cursor_id>, 4> costed;
            costed.reserve(filter_cursors.size());
            for (const auto id : filter_cursors) {
                costed.emplace_back(cursor_traits_type::producer_cost(cursor(id), variable), id);
            }
            std::stable_sort(costed.begin(), costed.end(),
                             [](const auto& a, const auto& b) { return a.first < b.first; });
            min_filter_cost = costed.front().first;
            for (std::size_t i = 0; i < costed.size(); ++i) {
                filter_cursors[i] = costed[i].second;
            }
        }

        const bool has_eligible_filter = (min_filter_cost < std::numeric_limits<uint64_t>::max() / 4);
        const bool use_leap =
            (leap_cursors.size() >= 2) &&
            (m_producer_mode == producer_mode::always_filter || !has_eligible_filter ||
             (m_producer_mode == producer_mode::dynamic && min_leap_cost <= min_filter_cost));

        if (use_leap) {
            bool handled_by_wm = false;
            if constexpr (has_wm_intersect) {
                if (leap_cursors.size() >= 2 && leap_cursors.size() <= 64) {
                    using wm_t = typename cursor_type::wm_type;
                    const wm_t* wms[64];
                    uint64_t L[64], R[64];
                    size_t wm_cnt = 0;
                    int expected_k_byte = -1;
                    uint64_t min_wm_sz = std::numeric_limits<uint64_t>::max();
                    uint64_t min_incompat_sz = std::numeric_limits<uint64_t>::max();
                    cursor_ids_type incompat_cursors;

                    cursor_ids_type wm_cursor_ids;

                    for (const auto id : leap_cursors) {
                        const auto wd = cursor(id).try_get_wm_data(variable);
                        if (wd.wm_ptr != nullptr && !wd.wm_ptr->empty() &&
                            (expected_k_byte < 0 || wd.wm_ptr->k_byte == expected_k_byte)) {
                            if (expected_k_byte < 0) {
                                expected_k_byte = wd.wm_ptr->k_byte;
                            }
                            wms[wm_cnt] = wd.wm_ptr;
                            L[wm_cnt] = wd.range[0];
                            R[wm_cnt] = wd.range[1];
                            wm_cursor_ids.push_back(id);
                            const uint64_t sz = (L[wm_cnt] <= R[wm_cnt]) ? (R[wm_cnt] - L[wm_cnt] + 1) : 0;
                            min_wm_sz = std::min(min_wm_sz, sz);
                            ++wm_cnt;
                        } else {
                            incompat_cursors.push_back(id);
                            min_incompat_sz = std::min(min_incompat_sz, cursor_traits_type::estimate(cursor(id), variable));
                        }
                    }

                    if (wm_cnt >= 2 && (incompat_cursors.empty() || min_wm_sz <= min_incompat_sz)) {
                        handled_by_wm = true;
                        if (m_wm_workspaces.size() <= depth) {
                            m_wm_workspaces.resize(depth + 1);
                        }
                        auto& ws = m_wm_workspaces[depth];

                        if (is_last_depth) {
                            cursor_type::for_each_wm_intersect(wms, L, R, wm_cnt, ws, [&](value_type candidate) {
                                if (context.should_stop(results.size())) {
                                    return false;
                                }
                                for (const auto id : incompat_cursors) {
                                    if (!cursor_traits_type::supports(cursor(id), variable, candidate, context)) {
                                        return !context.should_stop(results.size());
                                    }
                                }
                                for (const auto id : filter_cursors) {
                                    if (!cursor_traits_type::supports(cursor(id), variable, candidate, context)) {
                                        return !context.should_stop(results.size());
                                    }
                                }
                                if (context.should_stop(results.size())) {
                                    return false;
                                }
                                tuple[depth] = {variable, candidate};
                                emit(results, tuple);
                                return !context.should_stop(results.size());
                            });
                        } else {
                            using target_bwt_ptr_t = decltype(cursor(wm_cursor_ids[0]).target_bwt_for_down(variable));
                            target_bwt_ptr_t unique_targets[64];
                            uint8_t target_group[64];
                            size_t num_unique_targets = 0;
                            for (size_t j = 0; j < wm_cnt; ++j) {
                                target_bwt_ptr_t tb = cursor(wm_cursor_ids[j]).target_bwt_for_down(variable);
                                if (tb == nullptr) {
                                    target_group[j] = 0xFF;
                                } else {
                                    size_t g = 0;
                                    for (; g < num_unique_targets; ++g) {
                                        if (unique_targets[g] == tb) break;
                                    }
                                    if (g == num_unique_targets) {
                                        unique_targets[num_unique_targets++] = tb;
                                    }
                                    target_group[j] = static_cast<uint8_t>(g);
                                }
                            }

                            cursor_type::for_each_wm_intersect_with_ranks(
                                wms, L, R, wm_cnt, ws,
                                [&](value_type candidate, const uint64_t* r_l, const uint64_t* r_r) {
                                    if (context.should_stop(results.size())) {
                                        return false;
                                    }
                                    for (const auto id : incompat_cursors) {
                                        if (!cursor_traits_type::supports(cursor(id), variable, candidate, context)) {
                                            return !context.should_stop(results.size());
                                        }
                                    }
                                    for (const auto id : filter_cursors) {
                                        if (!cursor_traits_type::supports(cursor(id), variable, candidate, context)) {
                                            return !context.should_stop(results.size());
                                        }
                                    }
                                    if (context.should_stop(results.size())) {
                                        return false;
                                    }
                                    tuple[depth] = {variable, candidate};
                                    uint64_t cached_c[64];
                                    for (size_t g = 0; g < num_unique_targets; ++g) {
                                        cached_c[g] = unique_targets[g]->get_C(candidate);
                                    }
                                    for (size_t j = 0; j < wm_cnt; ++j) {
                                        if (target_group[j] != 0xFF) {
                                            cursor(wm_cursor_ids[j]).down_with_ranks_and_offset(
                                                variable, candidate, r_l[j], r_r[j], cached_c[target_group[j]]);
                                        } else {
                                            cursor(wm_cursor_ids[j]).down_with_ranks(variable, candidate, r_l[j], r_r[j]);
                                        }
                                    }
                                    for (const auto id : incompat_cursors) {
                                        cursor_traits_type::bind(cursor(id), variable, candidate);
                                    }
                                    for (const auto id : filter_cursors) {
                                        cursor_traits_type::bind(cursor(id), variable, candidate);
                                    }
                                    ordering_traits_type::down(*m_ordering);
                                    const bool complete = search(depth + 1, tuple, results, emit, context);
                                    for (const auto id : cursor_ids) {
                                        cursor_traits_type::unbind(cursor(id), variable);
                                    }
                                    ordering_traits_type::up(*m_ordering);
                                    return complete && !context.should_stop(results.size());
                                });
                        }
                        finish_seek(leap_cursors);
                    }
                }
            }
            if (!handled_by_wm) {
                if (leap_cursors.size() == 2) {
                    if (cursor_traits_type::estimate(cursor(leap_cursors[1]), variable) <
                        cursor_traits_type::estimate(cursor(leap_cursors[0]), variable)) {
                        std::swap(leap_cursors[0], leap_cursors[1]);
                    }
                } else {
                    std::sort(leap_cursors.begin(), leap_cursors.end(), [&](cursor_id left, cursor_id right) {
                        return cursor_traits_type::estimate(cursor(left), variable) <
                               cursor_traits_type::estimate(cursor(right), variable);
                    });
                }

                value_type candidate = seek_sorted(leap_cursors, variable, context);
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
                        const bool complete = search(depth + 1, tuple, results, emit, context);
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
                    candidate = seek_sorted(leap_cursors, variable, candidate + 1, context);
                }
                finish_seek(leap_cursors);
            }
        } else {
            cursor_id producer = cursor_ids[0];
            uint64_t min_cost = std::numeric_limits<uint64_t>::max();
            const auto& pool =
                (m_producer_mode == producer_mode::always_filter && !leap_cursors.empty())
                    ? leap_cursors
                    : ((m_producer_mode == producer_mode::always_producer && has_eligible_filter) ? filter_cursors
                                                                                                  : cursor_ids);
            for (const auto id : pool) {
                const auto cost = cursor_traits_type::producer_cost(cursor(id), variable);
                if (cost < min_cost) {
                    min_cost = cost;
                    producer = id;
                }
            }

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

                // Ordered iterators are tested first (their test is much cheaper),
                // then the RPQ filters from most to least selective.
                bool supported = true;
                for (const auto id : leap_cursors) {
                    if (id != producer && !cursor_traits_type::supports(cursor(id), variable, candidate, context)) {
                        supported = false;
                        break;
                    }
                }
                if (supported) {
                    for (const auto id : filter_cursors) {
                        if (id != producer &&
                            !cursor_traits_type::supports(cursor(id), variable, candidate, context)) {
                            supported = false;
                            break;
                        }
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
                const bool complete = search(depth + 1, tuple, results, emit, context);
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
    void run(Results& results, Emit emit, cgd::query::execution_context& context) {
        if (m_is_empty) {
            return;
        }
        for (auto& current : *m_cursors) {
            if (!cursor_traits_type::valid(current, context) || context.expired()) {
                return;
            }
        }
        tuple_type tuple(ordering_traits_type::size(*m_ordering));
        if constexpr (has_wm_intersect) {
            m_wm_workspaces.resize(ordering_traits_type::size(*m_ordering));
        }
        search(0, tuple, results, emit, context);
    }

  public:
    join_kernel(std::vector<cursor_type>& cursors, const var_to_cursors_type& var_to_cursors, ordering_type& ordering,
                bool is_empty = false, producer_mode mode = producer_mode::dynamic)
        : m_cursors(&cursors), m_var_to_cursors(&var_to_cursors), m_ordering(&ordering), m_is_empty(is_empty),
          m_producer_mode(mode) {}

    void set_producer_mode(producer_mode mode) {
        m_producer_mode = mode;
    }

    producer_mode get_producer_mode() const {
        return m_producer_mode;
    }

    template <class Results> void join(Results& results, size_type limit_results = 0, size_type timeout_seconds = 0) {
        cgd::query::execution_context context(cgd::query::execution_options::with_timeout(limit_results, timeout_seconds));
        run(results, [](Results& output, tuple_type& tuple) { output.add(tuple); }, context);
    }

    template <class Results> void join_filtered(Results& results, cgd::query::execution_context& context) {
        run(results, [](Results& output, tuple_type& tuple) { output.add(tuple); }, context);
    }
};

} // namespace cgd::ltj

#endif // CGD_LTJ_JOIN_HPP
