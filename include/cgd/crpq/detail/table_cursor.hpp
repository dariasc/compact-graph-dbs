#ifndef CGD_CRPQ_DETAIL_TABLE_CURSOR_HPP
#define CGD_CRPQ_DETAIL_TABLE_CURSOR_HPP

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <utility>
#include <vector>

#include <sdsl/bit_vectors.hpp>
#include <sdsl/select_support_mcl.hpp>

#include <cgd/cltj/detail/successor.hpp>
#include <cgd/crpq/compiled_query.hpp>
#include <cgd/ltj/triple_pattern.hpp>
#include <cgd/query/execution.hpp>
#include <cgd/rpq/algorithm.hpp>
#include <cgd/rpq/detail/bidirectional_session.hpp>
#include <cgd/rpq/session.hpp>

namespace cgd::crpq::detail {

// Compact relation table representing an upfront-materialized RPQ.
// Uses a single bitvector per direction (1 0^{l_1} 1 0^{l_2} ... 1 0^{l_M} 1)
// with rank and select support to find target ranges and perform Leapfrog leaps
// in O(1) time without storing range pairs or duplicating data.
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

    // Unary table (e.g. one endpoint constant or repeated variable)
    sdsl::bit_vector m_unary_bv;
    cgd::cltj::detail::succ_support_v<1> m_unary_succ;
    std::vector<value_type> m_unary_values;

    // Binary table: Forward direction (subject -> object)
    // Single bitvector encoding: 1 0^{l_1} 1 0^{l_2} ... 1 0^{l_M} 1 (sentinel)
    sdsl::bit_vector m_bv_fwd;
    sdsl::select_support_mcl<1> m_select1_fwd;
    sdsl::rank_support_v<1> m_rank1_fwd;
    sdsl::select_support_mcl<0> m_select0_fwd;
    std::vector<value_type> m_targets_fwd;
    value_type m_max_key_fwd = 0;
    size_type m_distinct_fwd = 0;

    // Binary table: Backward direction (object -> subject)
    // Single bitvector encoding: 1 0^{l_1} 1 0^{l_2} ... 1 0^{l_M} 1 (sentinel)
    sdsl::bit_vector m_bv_bwd;
    sdsl::select_support_mcl<1> m_select1_bwd;
    sdsl::rank_support_v<1> m_rank1_bwd;
    sdsl::select_support_mcl<0> m_select0_bwd;
    std::vector<value_type> m_targets_bwd;
    value_type m_max_key_bwd = 0;
    size_type m_distinct_bwd = 0;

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
        if (!m_unary_bv.empty()) {
            m_unary_succ.set_vector(&m_unary_bv);
        }
        if (!m_bv_fwd.empty()) {
            m_select1_fwd.set_vector(&m_bv_fwd);
            m_rank1_fwd.set_vector(&m_bv_fwd);
            m_select0_fwd.set_vector(&m_bv_fwd);
        }
        if (!m_bv_bwd.empty()) {
            m_select1_bwd.set_vector(&m_bv_bwd);
            m_rank1_bwd.set_vector(&m_bv_bwd);
            m_select0_bwd.set_vector(&m_bv_bwd);
        }
    }

    void copy_from(const table_cursor& o) {
        m_subject = o.m_subject;
        m_object = o.m_object;
        m_is_empty = o.m_is_empty;
        m_is_unary = o.m_is_unary;
        m_unary_var = o.m_unary_var;

        m_unary_bv = o.m_unary_bv;
        m_unary_succ = o.m_unary_succ;
        m_unary_values = o.m_unary_values;

        m_bv_fwd = o.m_bv_fwd;
        m_select1_fwd = o.m_select1_fwd;
        m_rank1_fwd = o.m_rank1_fwd;
        m_select0_fwd = o.m_select0_fwd;
        m_targets_fwd = o.m_targets_fwd;
        m_max_key_fwd = o.m_max_key_fwd;
        m_distinct_fwd = o.m_distinct_fwd;

        m_bv_bwd = o.m_bv_bwd;
        m_select1_bwd = o.m_select1_bwd;
        m_rank1_bwd = o.m_rank1_bwd;
        m_select0_bwd = o.m_select0_bwd;
        m_targets_bwd = o.m_targets_bwd;
        m_max_key_bwd = o.m_max_key_bwd;
        m_distinct_bwd = o.m_distinct_bwd;

        m_is_bound = o.m_is_bound;
        m_bound_values = o.m_bound_values;
        m_stack = o.m_stack;
        m_has_active_slice = o.m_has_active_slice;
        m_slice_is_forward = o.m_slice_is_forward;
        m_slice_begin = o.m_slice_begin;
        m_slice_end = o.m_slice_end;

        rebind_supports();
    }

    // Build single-bitvector representation: 1 0^{l_1} 1 0^{l_2} ... 1 0^{l_M} 1
    static void build_direction(const std::vector<std::pair<value_type, value_type>>& pairs,
                                sdsl::bit_vector& bv,
                                sdsl::select_support_mcl<1>& select1,
                                sdsl::rank_support_v<1>& rank1,
                                sdsl::select_support_mcl<0>& select0,
                                std::vector<value_type>& targets,
                                value_type& max_key,
                                size_type& distinct_count) {
        if (pairs.empty()) {
            distinct_count = 0;
            max_key = 0;
            return;
        }

        max_key = 0;
        for (const auto& p : pairs) {
            if (p.first > max_key) {
                max_key = p.first;
            }
        }

        // Single bitvector: 1 0^{l_1} 1 0^{l_2} ... 1 0^{l_M} 1 (sentinel)
        // Total ones: max_key + 1
        // Total zeros: pairs.size()
        const std::size_t total_bits = max_key + 1 + pairs.size();
        bv = sdsl::bit_vector(total_bits, 1);
        targets.resize(pairs.size());
        distinct_count = 0;

        std::size_t bit_pos = 0;
        std::size_t pair_idx = 0;
        for (value_type u = 1; u <= max_key; ++u) {
            bv[bit_pos++] = 1;
            bool has_target = false;
            while (pair_idx < pairs.size() && pairs[pair_idx].first == u) {
                targets[pair_idx] = pairs[pair_idx].second;
                bv[bit_pos++] = 0;
                ++pair_idx;
                has_target = true;
            }
            if (has_target) {
                ++distinct_count;
            }
        }
        // Sentinel node max_key + 1
        bv[bit_pos++] = 1;

        sdsl::util::init_support(select1, &bv);
        sdsl::util::init_support(rank1, &bv);
        sdsl::util::init_support(select0, &bv);
    }

    std::pair<std::size_t, std::size_t> get_forward_slice(value_type val) const {
        if (val < 1 || val > m_max_key_fwd) {
            return {0, 0};
        }
        const std::size_t pos_u = m_select1_fwd(val);
        const std::size_t pos_next = m_select1_fwd(val + 1);
        const std::size_t degree = pos_next - pos_u - 1;
        if (degree == 0) {
            return {0, 0};
        }
        const std::size_t start = pos_u - val + 1;
        const std::size_t end = start + degree;
        return {start, end};
    }

    std::pair<std::size_t, std::size_t> get_backward_slice(value_type val) const {
        if (val < 1 || val > m_max_key_bwd) {
            return {0, 0};
        }
        const std::size_t pos_u = m_select1_bwd(val);
        const std::size_t pos_next = m_select1_bwd(val + 1);
        const std::size_t degree = pos_next - pos_u - 1;
        if (degree == 0) {
            return {0, 0};
        }
        const std::size_t start = pos_u - val + 1;
        const std::size_t end = start + degree;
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
          m_unary_bv(std::move(o.m_unary_bv)),
          m_unary_succ(std::move(o.m_unary_succ)),
          m_unary_values(std::move(o.m_unary_values)),
          m_bv_fwd(std::move(o.m_bv_fwd)),
          m_select1_fwd(std::move(o.m_select1_fwd)),
          m_rank1_fwd(std::move(o.m_rank1_fwd)),
          m_select0_fwd(std::move(o.m_select0_fwd)),
          m_targets_fwd(std::move(o.m_targets_fwd)),
          m_max_key_fwd(o.m_max_key_fwd),
          m_distinct_fwd(o.m_distinct_fwd),
          m_bv_bwd(std::move(o.m_bv_bwd)),
          m_select1_bwd(std::move(o.m_select1_bwd)),
          m_rank1_bwd(std::move(o.m_rank1_bwd)),
          m_select0_bwd(std::move(o.m_select0_bwd)),
          m_targets_bwd(std::move(o.m_targets_bwd)),
          m_max_key_bwd(o.m_max_key_bwd),
          m_distinct_bwd(o.m_distinct_bwd),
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
            m_unary_bv = std::move(o.m_unary_bv);
            m_unary_succ = std::move(o.m_unary_succ);
            m_unary_values = std::move(o.m_unary_values);
            m_bv_fwd = std::move(o.m_bv_fwd);
            m_select1_fwd = std::move(o.m_select1_fwd);
            m_rank1_fwd = std::move(o.m_rank1_fwd);
            m_select0_fwd = std::move(o.m_select0_fwd);
            m_targets_fwd = std::move(o.m_targets_fwd);
            m_max_key_fwd = o.m_max_key_fwd;
            m_distinct_fwd = o.m_distinct_fwd;
            m_bv_bwd = std::move(o.m_bv_bwd);
            m_select1_bwd = std::move(o.m_select1_bwd);
            m_rank1_bwd = std::move(o.m_rank1_bwd);
            m_select0_bwd = std::move(o.m_select0_bwd);
            m_targets_bwd = std::move(o.m_targets_bwd);
            m_max_key_bwd = o.m_max_key_bwd;
            m_distinct_bwd = o.m_distinct_bwd;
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
            cur.m_unary_values = nodes;
            cur.m_unary_bv = sdsl::bit_vector(nodes.back() + 2, 0);
            for (const auto node : nodes) {
                cur.m_unary_bv[node] = 1;
            }
            cur.m_unary_succ = cgd::cltj::detail::succ_support_v<1>(&cur.m_unary_bv);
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
            cur.m_unary_values = nodes;
            cur.m_unary_bv = sdsl::bit_vector(nodes.back() + 2, 0);
            for (const auto node : nodes) {
                cur.m_unary_bv[node] = 1;
            }
            cur.m_unary_succ = cgd::cltj::detail::succ_support_v<1>(&cur.m_unary_bv);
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
            cur.m_unary_values = nodes;
            cur.m_unary_bv = sdsl::bit_vector(nodes.back() + 2, 0);
            for (const auto node : nodes) {
                cur.m_unary_bv[node] = 1;
            }
            cur.m_unary_succ = cgd::cltj::detail::succ_support_v<1>(&cur.m_unary_bv);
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
        build_direction(pairs_fwd, cur.m_bv_fwd, cur.m_select1_fwd, cur.m_rank1_fwd,
                        cur.m_select0_fwd, cur.m_targets_fwd, cur.m_max_key_fwd, cur.m_distinct_fwd);

        // Sort backward (v, u)
        std::vector<std::pair<value_type, value_type>> pairs_bwd;
        pairs_bwd.reserve(pairs_fwd.size());
        for (const auto& [u, v] : pairs_fwd) {
            pairs_bwd.emplace_back(v, u);
        }
        std::sort(pairs_bwd.begin(), pairs_bwd.end());
        pairs_bwd.erase(std::unique(pairs_bwd.begin(), pairs_bwd.end()), pairs_bwd.end());
        build_direction(pairs_bwd, cur.m_bv_bwd, cur.m_select1_bwd, cur.m_rank1_bwd,
                        cur.m_select0_bwd, cur.m_targets_bwd, cur.m_max_key_bwd, cur.m_distinct_bwd);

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
            return m_unary_values;
        }
        if (m_has_active_slice) {
            const auto& t = m_slice_is_forward ? m_targets_fwd : m_targets_bwd;
            if (m_slice_begin < m_slice_end) {
                results.assign(t.begin() + m_slice_begin, t.begin() + m_slice_end);
            }
            return results;
        }
        if (matches(m_subject, variable)) {
            results.reserve(m_distinct_fwd);
            value_type last_node = 0;
            for (std::size_t z = 1; z <= m_targets_fwd.size(); ++z) {
                const auto node = m_rank1_fwd(m_select0_fwd(z));
                if (node != last_node) {
                    results.push_back(node);
                    last_node = node;
                }
            }
            return results;
        }
        if (matches(m_object, variable)) {
            results.reserve(m_distinct_bwd);
            value_type last_node = 0;
            for (std::size_t z = 1; z <= m_targets_bwd.size(); ++z) {
                const auto node = m_rank1_bwd(m_select0_bwd(z));
                if (node != last_node) {
                    results.push_back(node);
                    last_node = node;
                }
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
            if (lower_bound >= m_unary_bv.size()) {
                return 0;
            }
            const auto next = m_unary_succ(lower_bound);
            return (next < m_unary_bv.size()) ? next : 0;
        }

        if (!m_is_bound[0] && !m_is_bound[1]) {
            if (lower_bound == 0) {
                lower_bound = 1;
            }
            if (matches(m_subject, variable)) {
                if (lower_bound > m_max_key_fwd) {
                    return 0;
                }
                const auto pos = m_select1_fwd(lower_bound);
                if (m_bv_fwd[pos + 1] == 0) {
                    return lower_bound;
                }
                const auto num_zeros = (pos + 1) - lower_bound;
                if (num_zeros >= m_targets_fwd.size()) {
                    return 0;
                }
                const auto next_zero_pos = m_select0_fwd(num_zeros + 1);
                return m_rank1_fwd(next_zero_pos);
            }
            if (matches(m_object, variable)) {
                if (lower_bound > m_max_key_bwd) {
                    return 0;
                }
                const auto pos = m_select1_bwd(lower_bound);
                if (m_bv_bwd[pos + 1] == 0) {
                    return lower_bound;
                }
                const auto num_zeros = (pos + 1) - lower_bound;
                if (num_zeros >= m_targets_bwd.size()) {
                    return 0;
                }
                const auto next_zero_pos = m_select0_bwd(num_zeros + 1);
                return m_rank1_bwd(next_zero_pos);
            }
            return 0;
        }

        // One variable is bound: search active slice in O(log(degree))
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
            return m_is_bound[0] ? 1 : m_unary_values.size();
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
            return candidate < m_unary_bv.size() && m_unary_bv[candidate] == 1;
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
            if (candidate < 1 || candidate > m_max_key_fwd) {
                return false;
            }
            return m_bv_fwd[m_select1_fwd(candidate) + 1] == 0;
        }
        if (matches(m_object, variable)) {
            if (candidate < 1 || candidate > m_max_key_bwd) {
                return false;
            }
            return m_bv_bwd[m_select1_bwd(candidate) + 1] == 0;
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
