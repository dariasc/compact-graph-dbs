#ifndef CGD_CRPQ_DETAIL_PATH_CURSOR_HPP
#define CGD_CRPQ_DETAIL_PATH_CURSOR_HPP

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <type_traits>
#include <utility>
#include <vector>

#include <cgd/cltj/query/iterator.hpp>
#include <cgd/crpq/compiled_query.hpp>
#include <cgd/crpq/detail/triple_veo_trait.hpp>
#include <cgd/ltj/triple_pattern.hpp>
#include <cgd/query/execution.hpp>
#include <cgd/ring/query/iterator.hpp>
#include <cgd/rpq/algorithm.hpp>
#include <cgd/rpq/backends/index.hpp>
#include <cgd/rpq/detail/algorithm_common.hpp>
#include <cgd/rpq/detail/bidirectional_session.hpp>
#include <cgd/rpq/session.hpp>

namespace cgd::crpq::detail {

template <class Index, class Var = uint8_t, class Value = uint64_t, class Enable = void>
struct default_triple_iterator;

template <class Index, class Var, class Value>
struct default_triple_iterator<Index, Var, Value, std::enable_if_t<requires { typename Index::bwt_type; }>> {
    using type = cgd::ring::iterator<Index, Var, Value>;
};

template <class Index, class Var, class Value>
struct default_triple_iterator<Index, Var, Value, std::enable_if_t<!requires { typename Index::bwt_type; }>> {
    using type = cgd::cltj::iterator<Index, Var, Value>;
};

template <class Index,
          class TripleIterator = typename default_triple_iterator<Index>::type,
          class Var = uint8_t,
          class Value = uint64_t>
class path_cursor {
  public:
    using index_type = Index;
    using triple_iterator_type = TripleIterator;
    using var_type = Var;
    using value_type = Value;
    using size_type = uint64_t;
    using session_type = cgd::rpq::session<index_type>;

  private:
    struct guard_stream {
        std::unique_ptr<cgd::ltj::triple_pattern> pattern;
        TripleIterator iterator;
        value_type current_val = 0;
        value_type last_query = 0;

        guard_stream(cgd::ltj::triple_pattern pat, index_type& index)
            : pattern(std::make_unique<cgd::ltj::triple_pattern>(std::move(pat))),
              iterator(pattern.get(), &index) {}

        guard_stream(guard_stream&& o) noexcept = default;
        guard_stream& operator=(guard_stream&& o) noexcept = default;
        guard_stream(const guard_stream&) = delete;
        guard_stream& operator=(const guard_stream&) = delete;
    };

    struct saved_state {
        std::optional<session_type> session;
        bool session_probed = false;
    };

    cgd::ltj::term_pattern m_subject;
    cgd::ltj::term_pattern m_object;
    bool m_repeated_var = false;
    cgd::rpq::algorithm<index_type> m_algorithm;
    cgd::rpq::evaluation m_strategy;
    cgd::rpq::reachability_mode m_reachability;
    std::unique_ptr<cgd::rpq::detail::bidirectional_session<index_type>> m_bidi_session;
    std::array<value_type, 2> m_bound_values{0, 0};
    std::array<bool, 2> m_is_bound{false, false};
    std::optional<session_type> m_session;
    bool m_session_probed = false;
    std::vector<saved_state> m_stack;

    // Predicate guards
    bool m_has_start_guard = false;
    bool m_has_end_guard = false;
    bool m_is_empty = false;
    bool m_accepts_empty = false;
    std::vector<guard_stream> m_start_guards;
    std::vector<guard_stream> m_end_guards;
    std::vector<cgd::rpq::detail::boundary_predicate> m_fwd_preds;
    std::vector<cgd::rpq::detail::boundary_predicate> m_bwd_preds;
    int m_cached_degree_slot = -1;
    value_type m_cached_degree_anchor = 0;
    size_type m_cached_degree_val = 0;

    bool matches(const cgd::ltj::term_pattern& endpoint, var_type variable) const {
        return endpoint.is_variable && static_cast<var_type>(endpoint.value) == variable;
    }

    int var_slot(var_type variable) const {
        if (matches(m_subject, variable)) {
            return 0;
        }
        if (matches(m_object, variable)) {
            return 1;
        }
        return -1;
    }

    bool is_bound(const cgd::ltj::term_pattern& endpoint) const {
        if (!endpoint.is_variable) {
            return true;
        }
        if (&endpoint == &m_subject) {
            return m_is_bound[0];
        }
        if (&endpoint == &m_object) {
            return m_repeated_var ? m_is_bound[0] : m_is_bound[1];
        }
        if (matches(m_subject, static_cast<var_type>(endpoint.value))) {
            return m_is_bound[0];
        }
        if (matches(m_object, static_cast<var_type>(endpoint.value))) {
            return m_repeated_var ? m_is_bound[0] : m_is_bound[1];
        }
        return false;
    }

    value_type bound_value(const cgd::ltj::term_pattern& endpoint) const {
        if (!endpoint.is_variable) {
            return static_cast<value_type>(endpoint.value);
        }
        if (&endpoint == &m_subject || matches(m_subject, static_cast<var_type>(endpoint.value))) {
            return m_bound_values[0];
        }
        return m_repeated_var ? m_bound_values[0] : m_bound_values[1];
    }

    cgd::rpq::term term_for(const cgd::ltj::term_pattern& endpoint) const {
        if (is_bound(endpoint)) {
            return cgd::rpq::term::constant(bound_value(endpoint));
        }
        return cgd::rpq::term::variable(static_cast<var_type>(endpoint.value));
    }

    session_type make_session(cgd::rpq::direction direction, value_type anchor) {
        return session_type(m_algorithm, direction, anchor, m_strategy);
    }

    session_type* bound_session() {
        const bool subject_bound = is_bound(m_subject);
        const bool object_bound = is_bound(m_object);
        if (subject_bound == object_bound) {
            return nullptr;
        }
        if (!m_session) {
            const auto direction = subject_bound ? cgd::rpq::direction::forward : cgd::rpq::direction::backward;
            m_session.emplace(m_algorithm, direction, subject_bound ? bound_value(m_subject) : bound_value(m_object),
                              m_strategy);
        }
        return &*m_session;
    }

    void init_guards(index_type& index, bool enable_guards) {
        const auto& mach = m_algorithm.machine();
        const bool accepts_empty = mach.accepts_forward(mach.initial_states());
        m_accepts_empty = accepts_empty;
        // Compute boundary predicates unconditionally; needed for both guards and filtered degree estimates.
        m_fwd_preds = cgd::rpq::detail::get_boundary_predicates(
            mach, cgd::rpq::detail::traversal_direction::forward);
        m_bwd_preds = cgd::rpq::detail::get_boundary_predicates(
            mach, cgd::rpq::detail::traversal_direction::backward);
        if (accepts_empty || !enable_guards) {
            return;
        }

        // Initialize start guards (outgoing from initial states)
        if (m_subject.is_variable) {
            const auto& fwd_preds = m_fwd_preds;
            if (!fwd_preds.empty()) {
                const auto s_var = static_cast<var_type>(m_subject.value);
                const auto dummy_var = static_cast<var_type>(s_var == 254 ? 253 : 254);
                m_start_guards.reserve(fwd_preds.size());
                bool any_non_empty = false;
                for (const auto& bp : fwd_preds) {
                    if (bp.predicate == 0) {
                        continue;
                    }
                    cgd::ltj::triple_pattern pat;
                    if (bp.is_subject) {
                        pat.var_s(s_var);
                        pat.const_p(bp.predicate);
                        pat.var_o(dummy_var);
                    } else {
                        pat.var_s(dummy_var);
                        pat.const_p(bp.predicate);
                        pat.var_o(s_var);
                    }
                    m_start_guards.emplace_back(std::move(pat), index);
                    if (!m_start_guards.back().iterator.is_empty()) {
                        any_non_empty = true;
                    }
                }
                if (!any_non_empty && !fwd_preds.empty()) {
                    m_is_empty = true;
                }
                m_has_start_guard = true;
            }
        }

        // Initialize end guards (incoming to final states)
        if (m_object.is_variable) {
            const auto& bwd_preds = m_bwd_preds;
            if (!bwd_preds.empty()) {
                const auto o_var = static_cast<var_type>(m_object.value);
                const auto dummy_var = static_cast<var_type>(o_var == 254 ? 253 : 254);
                m_end_guards.reserve(bwd_preds.size());
                bool any_non_empty = false;
                for (const auto& bp : bwd_preds) {
                    if (bp.predicate == 0) {
                        continue;
                    }
                    cgd::ltj::triple_pattern pat;
                    if (bp.is_subject) {
                        pat.var_s(o_var);
                        pat.const_p(bp.predicate);
                        pat.var_o(dummy_var);
                    } else {
                        pat.var_s(dummy_var);
                        pat.const_p(bp.predicate);
                        pat.var_o(o_var);
                    }
                    m_end_guards.emplace_back(std::move(pat), index);
                    if (!m_end_guards.back().iterator.is_empty()) {
                        any_non_empty = true;
                    }
                }
                if (!any_non_empty && !bwd_preds.empty()) {
                    m_is_empty = true;
                }
                m_has_end_guard = true;
            }
        }
    }

  public:
    path_cursor(compiled_path_pattern&& pattern, index_type& index,
                cgd::rpq::evaluation strategy = cgd::rpq::evaluation::nodewise,
                cgd::rpq::reachability_mode reachability = cgd::rpq::reachability_mode::unidirectional,
                bool enable_guards = true)
        : m_subject(pattern.term_s), m_object(pattern.term_o),
          m_repeated_var(m_subject.is_variable && m_object.is_variable && m_subject.value == m_object.value),
          m_algorithm(index, std::move(pattern.automaton)), m_strategy(strategy),
          m_reachability(reachability) {
        m_stack.reserve(8);
        init_guards(index, enable_guards);
    }

    bool is_empty() const {
        return m_is_empty;
    }

    bool valid(cgd::query::execution_context& context) {
        if (m_is_empty) {
            return false;
        }
        if (m_subject.is_variable || m_object.is_variable) {
            return true;
        }
        cgd::rpq::options options;
        options.result_limit = 1;
        options.context = &context;
        options.strategy = m_strategy;
        const auto result = m_algorithm.query(term_for(m_subject), term_for(m_object), options);
        if (result.status == cgd::rpq::completion::timed_out) {
            context.mark_timed_out();
        }
        return !result.pairs.empty();
    }

    bool in_last_level() const {
        if (m_repeated_var) {
            return false;
        }
        size_type count = 0;
        if (!is_bound(m_subject)) {
            ++count;
        }
        if (!is_bound(m_object) && (!m_subject.is_variable || m_subject.value != m_object.value)) {
            ++count;
        }
        return count == 1;
    }

    std::vector<value_type> seek_all(var_type variable) {
        std::vector<value_type> results;
        cgd::query::execution_context context;
        if (auto* session = bound_session()) {
            session->rewind();
            while (true) {
                auto val = session->next(context);
                if (val == 0) break;
                results.push_back(val);
            }
            return results;
        }
        if (m_has_start_guard && matches(m_subject, variable) && !is_bound(m_subject)) {
            value_type val = leap(variable, 1);
            while (val != 0) {
                results.push_back(val);
                val = leap(variable, val + 1);
            }
            leap_done();
            return results;
        }
        if (m_has_end_guard && matches(m_object, variable) && !is_bound(m_object)) {
            value_type val = leap_end(variable, 1);
            while (val != 0) {
                results.push_back(val);
                val = leap_end(variable, val + 1);
            }
            leap_done();
            return results;
        }
        return results;
    }

    value_type leap(var_type variable) {
        return leap(variable, 1);
    }

    value_type leap(var_type variable, value_type lower_bound) {
        if (m_has_start_guard && matches(m_subject, variable) && !is_bound(m_subject)) {
            value_type min_val = std::numeric_limits<value_type>::max();
            for (auto& g : m_start_guards) {
                if (g.current_val < lower_bound) {
                    g.current_val = g.iterator.leap(variable, lower_bound);
                }
                if (g.current_val != 0 && g.current_val < min_val) {
                    min_val = g.current_val;
                }
            }
            return (min_val == std::numeric_limits<value_type>::max()) ? 0 : min_val;
        }
        if (m_has_end_guard && matches(m_object, variable) && !is_bound(m_object)) {
            return leap_end(variable, lower_bound);
        }
        return 0;
    }

    value_type leap_end(var_type variable, value_type lower_bound) {
        if (m_has_end_guard && matches(m_object, variable) && !is_bound(m_object)) {
            value_type min_val = std::numeric_limits<value_type>::max();
            for (auto& g : m_end_guards) {
                if (g.current_val < lower_bound) {
                    g.current_val = g.iterator.leap(variable, lower_bound);
                }
                if (g.current_val != 0 && g.current_val < min_val) {
                    min_val = g.current_val;
                }
            }
            return (min_val == std::numeric_limits<value_type>::max()) ? 0 : min_val;
        }
        return 0;
    }

    void leap_done() {
        for (auto& g : m_start_guards) {
            g.iterator.leap_done();
            g.current_val = 0;
            g.last_query = 0;
        }
        for (auto& g : m_end_guards) {
            g.iterator.leap_done();
            g.current_val = 0;
            g.last_query = 0;
        }
    }

    void down(var_type variable, value_type value) {
        const bool single_var_rpq = (m_subject.is_variable != m_object.is_variable);
        if (!single_var_rpq) {
            saved_state state;
            state.session = std::move(m_session);
            state.session_probed = m_session_probed;
            m_stack.push_back(std::move(state));
            m_session.reset();
            m_session_probed = false;
        }

        const int slot = var_slot(variable);
        if (slot >= 0) {
            m_is_bound[slot] = true;
            m_bound_values[slot] = value;
            if (m_repeated_var) {
                m_is_bound[1] = true;
                m_bound_values[1] = value;
            }
        }
    }

    void up(var_type variable) {
        const int slot = var_slot(variable);
        if (slot >= 0) {
            m_is_bound[slot] = false;
            if (m_repeated_var) {
                m_is_bound[1] = false;
            }
        }
        const bool single_var_rpq = (m_subject.is_variable != m_object.is_variable);
        if (!single_var_rpq) {
            auto state = std::move(m_stack.back());
            m_stack.pop_back();
            m_session = std::move(state.session);
            m_session_probed = state.session_probed;
        }
    }

    bool is_leap_preferred(var_type variable) const {
        if (m_repeated_var) {
            return false;
        }
        if (m_has_start_guard && matches(m_subject, variable) && !is_bound(m_subject) && !is_bound(m_object)) {
            return true;
        }
        if (m_has_end_guard && matches(m_object, variable) && !is_bound(m_object) && !is_bound(m_subject)) {
            return true;
        }
        return false;
    }

    size_type filtered_anchor_degree(
        int slot,
        value_type anchor,
        const std::vector<cgd::rpq::detail::boundary_predicate>& preds) {
        if (m_cached_degree_slot == slot && m_cached_degree_anchor == anchor) {
            return m_cached_degree_val;
        }
        size_type deg = 0;
        for (const auto& bp : preds) {
            if (bp.predicate == 0) {
                continue;
            }
            cgd::ltj::triple_pattern pat;
            if (bp.is_subject) {
                pat.const_s(anchor);
                pat.const_p(bp.predicate);
                pat.var_o(0);
            } else {
                pat.var_s(0);
                pat.const_p(bp.predicate);
                pat.const_o(anchor);
            }
            TripleIterator it(&pat, &m_algorithm.index());
            if (!it.is_empty()) {
                deg += bp.is_subject ? triple_veo_trait<TripleIterator>::object(it)
                                     : triple_veo_trait<TripleIterator>::subject(it);
            }
        }
        const size_type res = deg + (m_accepts_empty ? 1 : 0);
        m_cached_degree_slot = slot;
        m_cached_degree_anchor = anchor;
        m_cached_degree_val = res;
        return res;
    }

    // Uniform per-anchor BFS probe budget for bound RPQ endpoints.
    static constexpr size_type kProbeBudget = 1024;

    size_type weight(var_type variable) {
        if (is_bound(m_subject) && is_bound(m_object)) {
            return 1;
        }
        const int slot = var_slot(variable);
        if (slot >= 0 && is_bound(slot == 0 ? m_object : m_subject)) {
            if (m_session.has_value() && m_session->complete()) {
                return static_cast<size_type>(m_session->size());
            }
            const auto& other_term = (slot == 0 ? m_object : m_subject);
            const auto anchor = bound_value(other_term);
            size_type observed = 0;

            if (m_reachability == cgd::rpq::reachability_mode::bidirectional) {
                if (!m_bidi_session) {
                    m_bidi_session = std::make_unique<cgd::rpq::detail::bidirectional_session<index_type>>(
                        m_algorithm.index(), m_algorithm.machine(), m_strategy);
                }
                if (!m_session_probed) {
                    cgd::query::execution_context probe_ctx;
                    if (slot == 1) {
                        m_bidi_session->probe_forward(anchor, kProbeBudget, kProbeBudget, probe_ctx);
                    } else {
                        m_bidi_session->probe_backward(anchor, kProbeBudget, kProbeBudget, probe_ctx);
                    }
                    m_session_probed = true;
                }
                const bool anchor_ready = (slot == 1) ? (m_bidi_session->source() == anchor)
                                                      : (m_bidi_session->target() == anchor);
                if (anchor_ready) {
                    const bool is_complete =
                        (slot == 1) ? m_bidi_session->forward_complete() : m_bidi_session->backward_complete();
                    if (is_complete) {
                        return static_cast<size_type>(
                            slot == 1 ? m_bidi_session->forward_accepted() : m_bidi_session->backward_accepted());
                    }
                    observed = static_cast<size_type>(
                        (slot == 1 ? m_bidi_session->forward_accepted() + m_bidi_session->forward_frontier_size()
                                   : m_bidi_session->backward_accepted() + m_bidi_session->backward_frontier_size()));
                }
            } else {
                // Bounded by both accepted count and expansion steps (one complete product-state per step).
                if (auto* session = bound_session()) {
                    if (!m_session_probed && !session->complete() && session->size() < kProbeBudget) {
                        cgd::query::execution_context probe_ctx;
                        size_type steps = 0;
                        while (!session->complete() && session->size() < kProbeBudget && steps < kProbeBudget) {
                            if (!session->probe_step(probe_ctx)) {
                                break;
                            }
                            ++steps;
                        }
                        m_session_probed = true;
                    }
                    if (session->complete()) {
                        return static_cast<size_type>(session->size());
                    }
                }
                if (m_session.has_value()) {
                    observed = static_cast<size_type>(m_session->size() + m_session->frontier_size());
                }
            }

            // Forward from a bound subject uses First(R); backward from a bound object uses Last(R).
            const auto& preds = (slot == 1 ? m_fwd_preds : m_bwd_preds);
            size_type est = 0;
            if (!preds.empty()) {
                est = filtered_anchor_degree(slot, anchor, preds);
            } else {
                est = (slot == 1)
                    ? cgd::rpq::detail::outgoing_degree(m_algorithm.index(), anchor)
                    : cgd::rpq::detail::incoming_degree(m_algorithm.index(), anchor);
            }
            est = std::max<size_type>(est, observed);
            return std::max<size_type>(1, est);
        }
        if (m_has_start_guard && matches(m_subject, variable) && !is_bound(m_subject)) {
            size_type sum = 0;
            for (auto& g : m_start_guards) {
                sum += g.iterator.interval_length(variable);
            }
            return std::max<size_type>(1, sum);
        }
        if (m_has_end_guard && matches(m_object, variable) && !is_bound(m_object)) {
            size_type sum = 0;
            for (auto& g : m_end_guards) {
                sum += g.iterator.interval_length(variable);
            }
            return std::max<size_type>(1, sum);
        }
        return std::numeric_limits<size_type>::max() / 2;
    }

    size_type interval_length(var_type variable) {
        return weight(variable);
    }

    uint64_t producer_cost(var_type variable) {
        if (m_repeated_var) {
            return std::numeric_limits<uint64_t>::max() / 4;
        }
        const int slot = var_slot(variable);
        if (slot < 0) {
            return std::numeric_limits<uint64_t>::max() / 4;
        }
        if (m_session.has_value() && m_session->complete()) {
            return static_cast<uint64_t>(m_session->size());
        }
        const auto w = weight(variable);
        if (w == std::numeric_limits<size_type>::max() / 2) {
            return std::numeric_limits<uint64_t>::max() / 4;
        }
        return std::max<uint64_t>(1, w);
    }

    value_type next_candidate(var_type variable, bool first, value_type previous,
                              cgd::query::execution_context& context) {
        const int slot = var_slot(variable);
        if (slot < 0) {
            return 0;
        }
        if (auto* session = bound_session()) {
            if (first) {
                session->rewind();
            }
            return session->next(context);
        }
        auto next_raw = [&](bool is_first, value_type prev) -> value_type {
            if (m_has_start_guard && slot == 0 && !is_bound(m_subject)) {
                if (is_first) {
                    leap_done();
                    return leap(variable, 1);
                }
                return leap(variable, prev + 1);
            }
            if (m_has_end_guard && (slot == 1 || m_repeated_var) && !is_bound(m_object)) {
                if (is_first) {
                    leap_done();
                    return leap_end(variable, 1);
                }
                return leap_end(variable, prev + 1);
            }
            return cgd::rpq::detail::next_index_node(m_algorithm.index(), is_first ? 0 : prev);
        };
        if (!m_repeated_var) {
            return next_raw(first, previous);
        }
        for (value_type cand = next_raw(first, previous); cand != 0; cand = next_raw(false, cand)) {
            if (supports(variable, cand, context)) {
                return cand;
            }
            if (context.expired()) {
                return 0;
            }
        }
        return 0;
    }

    bool supports_guard_list(std::vector<guard_stream>& guards, var_type variable, value_type candidate) {
        for (auto& g : guards) {
            if (candidate < g.last_query) {
                g.iterator.leap_done();
                g.current_val = 0;
                g.last_query = 0;
            }
            if (g.last_query != 0 && g.current_val == 0) {
                continue;
            }
            g.last_query = candidate;
            if (g.current_val < candidate) {
                g.current_val = g.iterator.leap(variable, candidate);
            }
            if (g.current_val == candidate) {
                return true;
            }
        }
        return false;
    }

    bool supports_start_guard(var_type variable, value_type candidate) {
        return supports_guard_list(m_start_guards, variable, candidate);
    }

    bool supports_end_guard(var_type variable, value_type candidate) {
        return supports_guard_list(m_end_guards, variable, candidate);
    }

    bool supports(var_type variable, value_type candidate, cgd::query::execution_context& context) {
        if (context.expired()) {
            context.mark_timed_out();
            return false;
        }

        const bool subject_bound = is_bound(m_subject);
        const bool object_bound = is_bound(m_object);

        if (m_reachability == cgd::rpq::reachability_mode::bidirectional) {
            if (subject_bound && matches(m_object, variable)) {
                if (m_session.has_value()) {
                    if (m_session->complete()) {
                        return m_session->contains(candidate, context);
                    }
                    if (m_session->peek_accepted(candidate)) {
                        return true;
                    }
                }
                const auto anchor = bound_value(m_subject);
                if (m_bidi_session && m_bidi_session->source() == anchor && m_bidi_session->forward_complete()) {
                    return m_bidi_session->contains_forward_only(candidate);
                }
                if (m_has_end_guard && !supports_end_guard(variable, candidate)) {
                    return false;
                }
                if (!m_bidi_session) {
                    m_bidi_session = std::make_unique<cgd::rpq::detail::bidirectional_session<index_type>>(
                        m_algorithm.index(), m_algorithm.machine(), m_strategy);
                }
                return m_bidi_session->contains(anchor, candidate, context);
            }
            if (object_bound && matches(m_subject, variable)) {
                if (m_session.has_value()) {
                    if (m_session->complete()) {
                        return m_session->contains(candidate, context);
                    }
                    if (m_session->peek_accepted(candidate)) {
                        return true;
                    }
                }
                const auto anchor = bound_value(m_object);
                if (m_bidi_session && m_bidi_session->target() == anchor && m_bidi_session->backward_complete()) {
                    return m_bidi_session->contains_backward_only(candidate);
                }
                if (m_has_start_guard && !supports_start_guard(variable, candidate)) {
                    return false;
                }
                if (!m_bidi_session) {
                    m_bidi_session = std::make_unique<cgd::rpq::detail::bidirectional_session<index_type>>(
                        m_algorithm.index(), m_algorithm.machine(), m_strategy);
                }
                return m_bidi_session->contains(candidate, anchor, context);
            }
        }

        const bool session_complete = m_session.has_value() && m_session->complete();
        if (subject_bound && matches(m_object, variable)) {
            if (!session_complete && m_has_end_guard && !supports_end_guard(variable, candidate)) {
                return false;
            }
            return bound_session()->contains(candidate, context);
        }
        if (object_bound && matches(m_subject, variable)) {
            if (!session_complete && m_has_start_guard && !supports_start_guard(variable, candidate)) {
                return false;
            }
            return bound_session()->contains(candidate, context);
        }

        if (!subject_bound && !object_bound) {
            const bool repeated_endpoint = matches(m_subject, variable) && matches(m_object, variable);
            if (repeated_endpoint) {
                if (m_has_start_guard && !supports_start_guard(variable, candidate)) {
                    return false;
                }
                if (m_has_end_guard && !supports_end_guard(variable, candidate)) {
                    return false;
                }
                session_type check_session(m_algorithm, cgd::rpq::direction::forward, candidate, m_strategy);
                return check_session.contains(candidate, context);
            }
            if (matches(m_subject, variable) && m_has_start_guard) {
                return supports_start_guard(variable, candidate);
            }
            if (matches(m_object, variable) && m_has_end_guard) {
                return supports_end_guard(variable, candidate);
            }
            return true;
        }
        return false;
    }

    void candidate_done(var_type) {
        if (m_session) {
            m_session->rewind();
        }
        leap_done();
    }
};

} // namespace cgd::crpq::detail

#endif // CGD_CRPQ_DETAIL_PATH_CURSOR_HPP
