#ifndef CGD_CRPQ_DETAIL_TABLE_CURSOR_HPP
#define CGD_CRPQ_DETAIL_TABLE_CURSOR_HPP

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <utility>
#include <vector>

#include <sdsl/sd_vector.hpp>

#include <cgd/crpq/compiled_query.hpp>
#include <cgd/ltj/triple_pattern.hpp>
#include <cgd/query/execution.hpp>
#include <cgd/rpq/algorithm.hpp>
#include <cgd/rpq/detail/bidirectional_session.hpp>
#include <cgd/rpq/session.hpp>

namespace cgd::crpq::detail {

// Compact relation table representing an upfront-materialized RPQ.
// Uses an Elias-Fano compressed CSR structure (sd_vector for keys and offsets,
// flat sorted arrays for targets). Provides O(log(U/m)) leaps on keys and O(1)
// neighbor slice indexing with optimal succinct space in all sparsity regimes.
template <class Var = uint8_t, class Value = uint64_t>
class table_cursor {
  public:
    using var_type = Var;
    using value_type = Value;
    using size_type = uint64_t;

  private:
    struct saved_state {
        std::size_t slice_begin = 0;
        std::size_t slice_end = 0;
        bool has_active_slice = false;
        bool slice_is_forward = true;
        std::array<bool, 2> is_bound{false, false};
        std::array<value_type, 2> bound_values{0, 0};
    };

    cgd::ltj::term_pattern m_subject{0, false};
    cgd::ltj::term_pattern m_object{0, false};
    bool m_is_empty = false;
    bool m_is_unary = false;
    var_type m_unary_var = 0;
    size_type m_unary_count = 0;

    // Unary table: Elias-Fano compressed bitvector over universe [0, max_node_id]
    sdsl::sd_vector<> m_unary_sd;
    sdsl::sd_vector<>::select_1_type m_unary_select;
    sdsl::sd_vector<>::rank_1_type m_unary_rank;

    // Binary table: Forward direction (subject -> object)
    sdsl::sd_vector<> m_keys_sd_fwd;
    sdsl::sd_vector<>::select_1_type m_keys_select_fwd;
    sdsl::sd_vector<>::rank_1_type m_keys_rank_fwd;
    size_type m_distinct_fwd = 0;

    sdsl::sd_vector<> m_offsets_sd_fwd;
    sdsl::sd_vector<>::select_1_type m_offsets_select_fwd;
    std::vector<value_type> m_targets_fwd;

    // Binary table: Backward direction (object -> subject)
    sdsl::sd_vector<> m_keys_sd_bwd;
    sdsl::sd_vector<>::select_1_type m_keys_select_bwd;
    sdsl::sd_vector<>::rank_1_type m_keys_rank_bwd;
    size_type m_distinct_bwd = 0;

    sdsl::sd_vector<> m_offsets_sd_bwd;
    sdsl::sd_vector<>::select_1_type m_offsets_select_bwd;
    std::vector<value_type> m_targets_bwd;

    // Current navigation state
    std::array<bool, 2> m_is_bound{false, false};
    std::array<value_type, 2> m_bound_values{0, 0};
    std::vector<saved_state> m_stack;

    // Active range in current slice
    bool m_has_active_slice = false;
    bool m_slice_is_forward = true;
    std::size_t m_slice_begin = 0;
    std::size_t m_slice_end = 0;

    bool matches(const cgd::ltj::term_pattern& endpoint, var_type variable) const {
        return endpoint.is_variable && static_cast<var_type>(endpoint.value) == variable;
    }

    void rebind_supports() {
        if (m_unary_sd.size() > 0 && m_unary_count > 0) {
            m_unary_select.set_vector(&m_unary_sd);
            m_unary_rank.set_vector(&m_unary_sd);
        }
        if (m_keys_sd_fwd.size() > 0 && m_distinct_fwd > 0) {
            m_keys_select_fwd.set_vector(&m_keys_sd_fwd);
            m_keys_rank_fwd.set_vector(&m_keys_sd_fwd);
            m_offsets_select_fwd.set_vector(&m_offsets_sd_fwd);
        }
        if (m_keys_sd_bwd.size() > 0 && m_distinct_bwd > 0) {
            m_keys_select_bwd.set_vector(&m_keys_sd_bwd);
            m_keys_rank_bwd.set_vector(&m_keys_sd_bwd);
            m_offsets_select_bwd.set_vector(&m_offsets_sd_bwd);
        }
    }

    void copy_from(const table_cursor& o) {
        m_subject = o.m_subject;
        m_object = o.m_object;
        m_is_empty = o.m_is_empty;
        m_is_unary = o.m_is_unary;
        m_unary_var = o.m_unary_var;
        m_unary_count = o.m_unary_count;

        m_unary_sd = o.m_unary_sd;

        m_keys_sd_fwd = o.m_keys_sd_fwd;
        m_distinct_fwd = o.m_distinct_fwd;
        m_offsets_sd_fwd = o.m_offsets_sd_fwd;
        m_targets_fwd = o.m_targets_fwd;

        m_keys_sd_bwd = o.m_keys_sd_bwd;
        m_distinct_bwd = o.m_distinct_bwd;
        m_offsets_sd_bwd = o.m_offsets_sd_bwd;
        m_targets_bwd = o.m_targets_bwd;

        m_is_bound = o.m_is_bound;
        m_bound_values = o.m_bound_values;
        m_stack = o.m_stack;
        m_has_active_slice = o.m_has_active_slice;
        m_slice_is_forward = o.m_slice_is_forward;
        m_slice_begin = o.m_slice_begin;
        m_slice_end = o.m_slice_end;

        rebind_supports();
    }

    // Build direction representation using Elias-Fano sd_vectors for keys and offsets
    static void build_direction(const std::vector<std::pair<value_type, value_type>>& pairs,
                                sdsl::sd_vector<>& keys_sd,
                                sdsl::sd_vector<>::select_1_type& keys_select,
                                sdsl::sd_vector<>::rank_1_type& keys_rank,
                                sdsl::sd_vector<>& offsets_sd,
                                sdsl::sd_vector<>::select_1_type& offsets_select,
                                std::vector<value_type>& targets,
                                size_type& distinct_count) {
        if (pairs.empty()) {
            distinct_count = 0;
            return;
        }

        std::vector<value_type> keys;
        std::vector<size_type> offsets;
        offsets.push_back(0);
        targets.resize(pairs.size());

        value_type cur_key = pairs[0].first;
        keys.push_back(cur_key);
        for (std::size_t i = 0; i < pairs.size(); ++i) {
            targets[i] = pairs[i].second;
            if (pairs[i].first != cur_key) {
                offsets.push_back(i);
                cur_key = pairs[i].first;
                keys.push_back(cur_key);
            }
        }
        offsets.push_back(pairs.size());
        distinct_count = keys.size();

        const uint64_t max_key = keys.back();
        sdsl::sd_vector_builder keys_builder(max_key + 1, distinct_count);
        for (const auto k : keys) {
            keys_builder.set(k);
        }
        keys_sd = sdsl::sd_vector<>(keys_builder);
        keys_select = sdsl::sd_vector<>::select_1_type(&keys_sd);
        keys_rank = sdsl::sd_vector<>::rank_1_type(&keys_sd);

        sdsl::sd_vector_builder offsets_builder(pairs.size() + 1, offsets.size());
        for (const auto o : offsets) {
            offsets_builder.set(o);
        }
        offsets_sd = sdsl::sd_vector<>(offsets_builder);
        offsets_select = sdsl::sd_vector<>::select_1_type(&offsets_sd);
    }

    std::pair<std::size_t, std::size_t> get_forward_slice(value_type val) const {
        if (val >= m_keys_sd_fwd.size() || m_keys_sd_fwd[val] == 0) {
            return {0, 0};
        }
        const auto key_idx = m_keys_rank_fwd(val) + 1;
        const auto start = m_offsets_select_fwd(key_idx);
        const auto end = m_offsets_select_fwd(key_idx + 1);
        return {start, end};
    }

    std::pair<std::size_t, std::size_t> get_backward_slice(value_type val) const {
        if (val >= m_keys_sd_bwd.size() || m_keys_sd_bwd[val] == 0) {
            return {0, 0};
        }
        const auto key_idx = m_keys_rank_bwd(val) + 1;
        const auto start = m_offsets_select_bwd(key_idx);
        const auto end = m_offsets_select_bwd(key_idx + 1);
        return {start, end};
    }

  public:
    table_cursor() = default;

    table_cursor(const table_cursor& o) {
        copy_from(o);
    }

    table_cursor& operator=(const table_cursor& o) {
        if (this != &o) {
            copy_from(o);
        }
        return *this;
    }

    table_cursor(table_cursor&& o) noexcept
        : m_subject(o.m_subject),
          m_object(o.m_object),
          m_is_empty(o.m_is_empty),
          m_is_unary(o.m_is_unary),
          m_unary_var(o.m_unary_var),
          m_unary_count(o.m_unary_count),
          m_unary_sd(std::move(o.m_unary_sd)),
          m_keys_sd_fwd(std::move(o.m_keys_sd_fwd)),
          m_distinct_fwd(o.m_distinct_fwd),
          m_offsets_sd_fwd(std::move(o.m_offsets_sd_fwd)),
          m_targets_fwd(std::move(o.m_targets_fwd)),
          m_keys_sd_bwd(std::move(o.m_keys_sd_bwd)),
          m_distinct_bwd(o.m_distinct_bwd),
          m_offsets_sd_bwd(std::move(o.m_offsets_sd_bwd)),
          m_targets_bwd(std::move(o.m_targets_bwd)),
          m_is_bound(o.m_is_bound),
          m_bound_values(o.m_bound_values),
          m_stack(std::move(o.m_stack)),
          m_has_active_slice(o.m_has_active_slice),
          m_slice_is_forward(o.m_slice_is_forward),
          m_slice_begin(o.m_slice_begin),
          m_slice_end(o.m_slice_end) {
        rebind_supports();
    }

    table_cursor& operator=(table_cursor&& o) noexcept {
        if (this != &o) {
            m_subject = o.m_subject;
            m_object = o.m_object;
            m_is_empty = o.m_is_empty;
            m_is_unary = o.m_is_unary;
            m_unary_var = o.m_unary_var;
            m_unary_count = o.m_unary_count;
            m_unary_sd = std::move(o.m_unary_sd);
            m_keys_sd_fwd = std::move(o.m_keys_sd_fwd);
            m_distinct_fwd = o.m_distinct_fwd;
            m_offsets_sd_fwd = std::move(o.m_offsets_sd_fwd);
            m_targets_fwd = std::move(o.m_targets_fwd);
            m_keys_sd_bwd = std::move(o.m_keys_sd_bwd);
            m_distinct_bwd = o.m_distinct_bwd;
            m_offsets_sd_bwd = std::move(o.m_offsets_sd_bwd);
            m_targets_bwd = std::move(o.m_targets_bwd);
            m_is_bound = o.m_is_bound;
            m_bound_values = o.m_bound_values;
            m_stack = std::move(o.m_stack);
            m_has_active_slice = o.m_has_active_slice;
            m_slice_is_forward = o.m_slice_is_forward;
            m_slice_begin = o.m_slice_begin;
            m_slice_end = o.m_slice_end;
            rebind_supports();
        }
        return *this;
    }

    template <class Index>
    static table_cursor build(compiled_path_pattern&& pattern, Index& index,
                             cgd::rpq::evaluation strategy = cgd::rpq::evaluation::nodewise,
                             cgd::rpq::reachability_mode reachability = cgd::rpq::reachability_mode::unidirectional,
                             cgd::query::execution_context* context = nullptr) {
        table_cursor cur;
        cur.m_subject = pattern.term_s;
        cur.m_object = pattern.term_o;

        if (context != nullptr && context->expired()) {
            context->mark_timed_out();
            cur.m_is_empty = true;
            return cur;
        }

        const bool s_var = pattern.s_is_variable();
        const bool o_var = pattern.o_is_variable();

        // 1. Ground path (constant -> constant)
        if (!s_var && !o_var) {
            cgd::query::execution_context local_ctx;
            auto& ctx = context != nullptr ? *context : local_ctx;
            bool reached = false;
            if (reachability == cgd::rpq::reachability_mode::bidirectional) {
                cgd::rpq::detail::bidirectional_session<Index> bidi(index, pattern.automaton, strategy);
                reached = bidi.contains(pattern.term_s.value, pattern.term_o.value, ctx);
            } else {
                cgd::rpq::session<Index> sess(index, pattern.automaton, cgd::rpq::direction::forward,
                                              pattern.term_s.value, strategy);
                reached = sess.contains(pattern.term_o.value, ctx);
            }
            if (context != nullptr && context->expired()) {
                context->mark_timed_out();
                cur.m_is_empty = true;
                return cur;
            }
            if (!reached) {
                cur.m_is_empty = true;
            }
            return cur;
        }

        // 2. Repeated variable (?u -> ?u)
        if (s_var && o_var && pattern.term_s.value == pattern.term_o.value) {
            cur.m_is_unary = true;
            cur.m_unary_var = static_cast<var_type>(pattern.term_s.value);
            cgd::rpq::algorithm<Index> algo(index, std::move(pattern.automaton));
            cgd::rpq::options opts;
            opts.strategy = strategy;
            opts.context = context;
            auto res = algo.query(cgd::rpq::term::variable(pattern.term_s.value),
                                  cgd::rpq::term::variable(pattern.term_s.value), opts);
            if (context != nullptr && (context->expired() || res.status == cgd::rpq::completion::timed_out)) {
                context->mark_timed_out();
                cur.m_is_empty = true;
                return cur;
            }
            std::vector<value_type> nodes;
            nodes.reserve(res.pairs.size());
            for (const auto& [u, v] : res.pairs) {
                if (u == v) {
                    nodes.push_back(u);
                }
            }
            std::sort(nodes.begin(), nodes.end());
            nodes.erase(std::unique(nodes.begin(), nodes.end()), nodes.end());
            if (nodes.empty()) {
                cur.m_is_empty = true;
                return cur;
            }
            cur.m_unary_count = nodes.size();
            sdsl::sd_vector_builder builder(nodes.back() + 1, nodes.size());
            for (const auto node : nodes) {
                builder.set(node);
            }
            cur.m_unary_sd = sdsl::sd_vector<>(builder);
            cur.m_unary_select = sdsl::sd_vector<>::select_1_type(&cur.m_unary_sd);
            cur.m_unary_rank = sdsl::sd_vector<>::rank_1_type(&cur.m_unary_sd);
            return cur;
        }

        // 3. Anchored forward (constant -> ?v)
        if (!s_var && o_var) {
            cur.m_is_unary = true;
            cur.m_unary_var = static_cast<var_type>(pattern.term_o.value);
            cgd::rpq::session<Index> sess(index, pattern.automaton, cgd::rpq::direction::forward,
                                          pattern.term_s.value, strategy);
            cgd::query::execution_context local_ctx;
            auto& ctx = context != nullptr ? *context : local_ctx;
            std::vector<value_type> nodes;
            for (auto node = sess.next(ctx); node != 0; node = sess.next(ctx)) {
                if (context != nullptr && context->expired()) {
                    context->mark_timed_out();
                    cur.m_is_empty = true;
                    return cur;
                }
                nodes.push_back(node);
            }
            if (context != nullptr && context->expired()) {
                context->mark_timed_out();
                cur.m_is_empty = true;
                return cur;
            }
            std::sort(nodes.begin(), nodes.end());
            nodes.erase(std::unique(nodes.begin(), nodes.end()), nodes.end());
            if (nodes.empty()) {
                cur.m_is_empty = true;
                return cur;
            }
            cur.m_unary_count = nodes.size();
            sdsl::sd_vector_builder builder(nodes.back() + 1, nodes.size());
            for (const auto node : nodes) {
                builder.set(node);
            }
            cur.m_unary_sd = sdsl::sd_vector<>(builder);
            cur.m_unary_select = sdsl::sd_vector<>::select_1_type(&cur.m_unary_sd);
            cur.m_unary_rank = sdsl::sd_vector<>::rank_1_type(&cur.m_unary_sd);
            return cur;
        }

        // 4. Anchored backward (?u -> constant)
        if (s_var && !o_var) {
            cur.m_is_unary = true;
            cur.m_unary_var = static_cast<var_type>(pattern.term_s.value);
            cgd::rpq::session<Index> sess(index, pattern.automaton, cgd::rpq::direction::backward,
                                          pattern.term_o.value, strategy);
            cgd::query::execution_context local_ctx;
            auto& ctx = context != nullptr ? *context : local_ctx;
            std::vector<value_type> nodes;
            for (auto node = sess.next(ctx); node != 0; node = sess.next(ctx)) {
                if (context != nullptr && context->expired()) {
                    context->mark_timed_out();
                    cur.m_is_empty = true;
                    return cur;
                }
                nodes.push_back(node);
            }
            if (context != nullptr && context->expired()) {
                context->mark_timed_out();
                cur.m_is_empty = true;
                return cur;
            }
            std::sort(nodes.begin(), nodes.end());
            nodes.erase(std::unique(nodes.begin(), nodes.end()), nodes.end());
            if (nodes.empty()) {
                cur.m_is_empty = true;
                return cur;
            }
            cur.m_unary_count = nodes.size();
            sdsl::sd_vector_builder builder(nodes.back() + 1, nodes.size());
            for (const auto node : nodes) {
                builder.set(node);
            }
            cur.m_unary_sd = sdsl::sd_vector<>(builder);
            cur.m_unary_select = sdsl::sd_vector<>::select_1_type(&cur.m_unary_sd);
            cur.m_unary_rank = sdsl::sd_vector<>::rank_1_type(&cur.m_unary_sd);
            return cur;
        }

        // 5. Binary table (?u -> ?v)
        cgd::rpq::algorithm<Index> algo(index, std::move(pattern.automaton));
        cgd::rpq::options opts;
        opts.strategy = strategy;
        opts.context = context;
        auto res = algo.query(cgd::rpq::term::variable(pattern.term_s.value),
                              cgd::rpq::term::variable(pattern.term_o.value), opts);
        if (context != nullptr && (context->expired() || res.status == cgd::rpq::completion::timed_out)) {
            context->mark_timed_out();
            cur.m_is_empty = true;
            return cur;
        }
        if (res.pairs.empty()) {
            cur.m_is_empty = true;
            return cur;
        }

        // Sort forward (u, v)
        auto pairs_fwd = res.pairs;
        std::sort(pairs_fwd.begin(), pairs_fwd.end());
        pairs_fwd.erase(std::unique(pairs_fwd.begin(), pairs_fwd.end()), pairs_fwd.end());
        build_direction(pairs_fwd, cur.m_keys_sd_fwd, cur.m_keys_select_fwd, cur.m_keys_rank_fwd,
                        cur.m_offsets_sd_fwd, cur.m_offsets_select_fwd, cur.m_targets_fwd, cur.m_distinct_fwd);

        // Sort backward (v, u)
        std::vector<std::pair<value_type, value_type>> pairs_bwd;
        pairs_bwd.reserve(pairs_fwd.size());
        for (const auto& [u, v] : pairs_fwd) {
            pairs_bwd.emplace_back(v, u);
        }
        std::sort(pairs_bwd.begin(), pairs_bwd.end());
        pairs_bwd.erase(std::unique(pairs_bwd.begin(), pairs_bwd.end()), pairs_bwd.end());
        build_direction(pairs_bwd, cur.m_keys_sd_bwd, cur.m_keys_select_bwd, cur.m_keys_rank_bwd,
                        cur.m_offsets_sd_bwd, cur.m_offsets_select_bwd, cur.m_targets_bwd, cur.m_distinct_bwd);

        return cur;
    }

    bool is_empty() const {
        return m_is_empty;
    }

    bool in_last_level() const {
        if (m_is_unary) {
            return true;
        }
        return m_is_bound[0] || m_is_bound[1];
    }

    auto seek_all(var_type variable) {
        std::vector<value_type> results;
        if (m_is_empty) {
            return results;
        }
        if (m_is_unary) {
            results.resize(m_unary_count);
            for (size_type i = 1; i <= m_unary_count; ++i) {
                results[i - 1] = m_unary_select(i);
            }
            return results;
        }
        if (m_has_active_slice) {
            const auto& t = m_slice_is_forward ? m_targets_fwd : m_targets_bwd;
            if (m_slice_begin < m_slice_end) {
                results.assign(t.begin() + m_slice_begin, t.begin() + m_slice_end);
            }
            return results;
        }
        if (matches(m_subject, variable)) {
            results.resize(m_distinct_fwd);
            for (size_type i = 1; i <= m_distinct_fwd; ++i) {
                results[i - 1] = m_keys_select_fwd(i);
            }
            return results;
        }
        if (matches(m_object, variable)) {
            results.resize(m_distinct_bwd);
            for (size_type i = 1; i <= m_distinct_bwd; ++i) {
                results[i - 1] = m_keys_select_bwd(i);
            }
            return results;
        }
        return results;
    }

    value_type leap(var_type variable, value_type lower_bound = 0) {
        if (m_is_empty) {
            return 0;
        }
        if (m_is_unary) {
            if (lower_bound >= m_unary_sd.size()) {
                return 0;
            }
            const auto r = m_unary_rank(lower_bound);
            if (r >= m_unary_count) {
                return 0;
            }
            return m_unary_select(r + 1);
        }

        if (!m_is_bound[0] && !m_is_bound[1]) {
            if (matches(m_subject, variable)) {
                if (lower_bound >= m_keys_sd_fwd.size()) {
                    return 0;
                }
                const auto r = m_keys_rank_fwd(lower_bound);
                if (r >= m_distinct_fwd) {
                    return 0;
                }
                return m_keys_select_fwd(r + 1);
            }
            if (matches(m_object, variable)) {
                if (lower_bound >= m_keys_sd_bwd.size()) {
                    return 0;
                }
                const auto r = m_keys_rank_bwd(lower_bound);
                if (r >= m_distinct_bwd) {
                    return 0;
                }
                return m_keys_select_bwd(r + 1);
            }
            return 0;
        }

        // Active slice leap
        if (m_slice_begin >= m_slice_end) {
            return 0;
        }
        const auto& t = m_slice_is_forward ? m_targets_fwd : m_targets_bwd;
        const auto it = std::lower_bound(t.begin() + m_slice_begin, t.begin() + m_slice_end, lower_bound);
        return (it != t.begin() + m_slice_end) ? *it : 0;
    }

    void leap_done() {}

    void down(var_type variable, value_type value) {
        saved_state state;
        state.slice_begin = m_slice_begin;
        state.slice_end = m_slice_end;
        state.has_active_slice = m_has_active_slice;
        state.slice_is_forward = m_slice_is_forward;
        state.is_bound = m_is_bound;
        state.bound_values = m_bound_values;
        m_stack.push_back(state);

        if (m_is_unary) {
            m_is_bound[0] = true;
            m_bound_values[0] = value;
            return;
        }

        if (!m_is_bound[0] && !m_is_bound[1]) {
            if (matches(m_subject, variable)) {
                m_is_bound[0] = true;
                m_bound_values[0] = value;
                const auto [begin, end] = get_forward_slice(value);
                m_slice_begin = begin;
                m_slice_end = end;
                m_has_active_slice = true;
                m_slice_is_forward = true;
            } else if (matches(m_object, variable)) {
                m_is_bound[1] = true;
                m_bound_values[1] = value;
                const auto [begin, end] = get_backward_slice(value);
                m_slice_begin = begin;
                m_slice_end = end;
                m_has_active_slice = true;
                m_slice_is_forward = false;
            }
        } else {
            if (matches(m_subject, variable)) {
                m_is_bound[0] = true;
                m_bound_values[0] = value;
            } else if (matches(m_object, variable)) {
                m_is_bound[1] = true;
                m_bound_values[1] = value;
            }
        }
    }

    void up(var_type) {
        auto state = m_stack.back();
        m_stack.pop_back();
        m_slice_begin = state.slice_begin;
        m_slice_end = state.slice_end;
        m_has_active_slice = state.has_active_slice;
        m_slice_is_forward = state.slice_is_forward;
        m_is_bound = state.is_bound;
        m_bound_values = state.bound_values;
    }

    size_type interval_length(var_type variable) {
        return weight(variable);
    }

    size_type weight(var_type variable) {
        if (m_is_empty) {
            return 0;
        }
        if (m_is_unary) {
            return m_is_bound[0] ? 1 : m_unary_count;
        }
        if (m_is_bound[0] && m_is_bound[1]) {
            return 1;
        }
        if (m_has_active_slice) {
            return m_slice_end - m_slice_begin;
        }
        if (matches(m_subject, variable)) {
            return m_distinct_fwd;
        }
        if (matches(m_object, variable)) {
            return m_distinct_bwd;
        }
        return 1;
    }

    uint64_t producer_cost(var_type variable) {
        return std::max<uint64_t>(1, weight(variable));
    }

    value_type next_candidate(var_type variable, bool first, value_type previous,
                              cgd::query::execution_context& context) {
        if (context.expired()) {
            context.mark_timed_out();
            return 0;
        }
        return first ? leap(variable, 0) : leap(variable, previous + 1);
    }

    bool supports(var_type variable, value_type candidate, cgd::query::execution_context& context) {
        if (context.expired()) {
            context.mark_timed_out();
            return false;
        }
        if (m_is_empty) {
            return false;
        }
        if (m_is_unary) {
            return candidate < m_unary_sd.size() && m_unary_sd[candidate] == 1;
        }
        if (m_is_bound[0] && m_is_bound[1]) {
            return true;
        }
        if (m_has_active_slice) {
            if (m_slice_begin >= m_slice_end) {
                return false;
            }
            const auto& t = m_slice_is_forward ? m_targets_fwd : m_targets_bwd;
            return std::binary_search(t.begin() + m_slice_begin, t.begin() + m_slice_end, candidate);
        }
        if (matches(m_subject, variable)) {
            return candidate < m_keys_sd_fwd.size() && m_keys_sd_fwd[candidate] == 1;
        }
        if (matches(m_object, variable)) {
            return candidate < m_keys_sd_bwd.size() && m_keys_sd_bwd[candidate] == 1;
        }
        return false;
    }

    void candidate_done(var_type) {}

    bool valid(cgd::query::execution_context& context) const {
        if (context.expired()) {
            return false;
        }
        return !m_is_empty;
    }

    bool is_leap_preferred(var_type) const {
        return true;
    }
};

} // namespace cgd::crpq::detail

#endif // CGD_CRPQ_DETAIL_TABLE_CURSOR_HPP
