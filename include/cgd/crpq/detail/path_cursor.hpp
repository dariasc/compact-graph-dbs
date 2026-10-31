#ifndef CGD_CRPQ_DETAIL_PATH_CURSOR_HPP
#define CGD_CRPQ_DETAIL_PATH_CURSOR_HPP

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

#include <cgd/crpq/compiled_query.hpp>
#include <cgd/crpq/path_evaluation.hpp>
#include <cgd/query/execution.hpp>
#include <cgd/rpq/algorithm.hpp>
#include <cgd/rpq/detail/bidirectional_session.hpp>
#include <cgd/rpq/session.hpp>

namespace cgd::crpq::detail {

template <class Index, class Var = uint8_t, class Value = uint64_t> class path_cursor {
  public:
    using index_type = Index;
    using var_type = Var;
    using value_type = Value;
    using size_type = uint64_t;
    using session_type = cgd::rpq::session<index_type>;

  private:
    struct endpoint_state {
        std::vector<value_type> candidates;
        std::size_t position = 0;
        bool has_candidates = false;
        bool exceeded_budget = false;

        void clear() {
            candidates.clear();
            position = 0;
            has_candidates = false;
            exceeded_budget = false;
        }
    };

    struct saved_state {
        std::array<endpoint_state, 2> endpoints;
        std::optional<session_type> session;
    };

    cgd::ltj::term_pattern m_subject;
    cgd::ltj::term_pattern m_object;
    bool m_repeated_var = false;
    cgd::rpq::algorithm<index_type> m_algorithm;
    path_evaluation m_evaluation;
    cgd::rpq::evaluation m_strategy;
    cgd::rpq::reachability_mode m_reachability;
    std::unique_ptr<cgd::rpq::detail::bidirectional_session<index_type>> m_bidi_session;
    std::array<value_type, 2> m_bound_values{0, 0};
    std::array<bool, 2> m_is_bound{false, false};
    std::array<endpoint_state, 2> m_endpoints;
    std::optional<session_type> m_session;
    std::vector<saved_state> m_stack;
    std::optional<session_type> m_prepared_session;
    var_type m_prepared_variable{};
    value_type m_prepared_value = 0;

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

    std::vector<value_type> evaluate(var_type variable, cgd::query::execution_context& context) {
        cgd::rpq::options options;
        options.context = &context;
        options.strategy = m_strategy;
        const auto result = m_algorithm.query(term_for(m_subject), term_for(m_object), options);
        if (result.status == cgd::rpq::completion::timed_out) {
            context.mark_timed_out();
        }

        std::vector<value_type> values;
        values.reserve(result.pairs.size());
        const bool subject_variable = matches(m_subject, variable);
        for (const auto& pair : result.pairs) {
            values.push_back(subject_variable ? static_cast<value_type>(pair.first)
                                              : static_cast<value_type>(pair.second));
        }
        std::sort(values.begin(), values.end());
        values.erase(std::unique(values.begin(), values.end()), values.end());
        return values;
    }

    const std::vector<value_type>& candidates(var_type variable, cgd::query::execution_context& context) {
        const int slot = var_slot(variable);
        if (slot < 0) {
            static const std::vector<value_type> empty;
            return empty;
        }
        auto& ep = m_endpoints[slot];
        if (ep.has_candidates) {
            return ep.candidates;
        }
        ep.candidates = evaluate(variable, context);
        ep.has_candidates = true;
        return ep.candidates;
    }

    bool supports_with_new_anchor(var_type variable, value_type candidate, cgd::query::execution_context& context) {
        const bool subject_candidate = matches(m_subject, variable);
        const bool object_candidate = matches(m_object, variable);
        if (subject_candidate && object_candidate) {
            session_type check_session(m_algorithm, cgd::rpq::direction::forward, candidate, m_strategy);
            return check_session.contains(candidate, context);
        }

        const auto direction = subject_candidate ? cgd::rpq::direction::forward : cgd::rpq::direction::backward;
        auto session = make_session(direction, candidate);
        const bool supported = session.has_any(context);
        if (supported) {
            m_prepared_variable = variable;
            m_prepared_value = candidate;
            m_prepared_session = std::move(session);
        }
        return supported;
    }

  public:
    path_cursor(compiled_path_pattern&& pattern, index_type& index, path_evaluation evaluation,
                cgd::rpq::evaluation strategy,
                cgd::rpq::reachability_mode reachability = cgd::rpq::reachability_mode::unidirectional)
        : m_subject(pattern.term_s), m_object(pattern.term_o),
          m_repeated_var(m_subject.is_variable && m_object.is_variable && m_subject.value == m_object.value),
          m_algorithm(index, std::move(pattern.automaton)),
          m_evaluation(evaluation), m_strategy(strategy), m_reachability(reachability) {
        m_stack.reserve(8);
    }

    bool is_empty() {
        return false;
    }

    bool valid(cgd::query::execution_context& context) {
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
        cgd::query::execution_context context;
        return candidates(variable, context);
    }

    value_type leap(var_type variable) {
        cgd::query::execution_context context;
        const auto& values = candidates(variable, context);
        return values.empty() ? 0 : values.front();
    }

    value_type leap(var_type variable, value_type lower_bound) {
        cgd::query::execution_context context;
        const auto& values = candidates(variable, context);
        const auto found = std::lower_bound(values.begin(), values.end(), lower_bound);
        return found == values.end() ? 0 : *found;
    }

    void leap_done() {}

    void down(var_type variable, value_type value) {
        saved_state state;
        state.endpoints[0] = std::move(m_endpoints[0]);
        state.endpoints[1] = std::move(m_endpoints[1]);
        state.session = std::move(m_session);
        m_stack.push_back(std::move(state));

        m_endpoints[0].clear();
        m_endpoints[1].clear();

        const int slot = var_slot(variable);
        if (slot >= 0) {
            m_is_bound[slot] = true;
            m_bound_values[slot] = value;
            if (m_repeated_var) {
                m_is_bound[1] = true;
                m_bound_values[1] = value;
            }
        }

        if (m_prepared_session && m_prepared_variable == variable && m_prepared_value == value) {
            m_session = std::move(m_prepared_session);
        } else {
            m_session.reset();
        }
        m_prepared_session.reset();
    }

    void up(var_type variable) {
        const int slot = var_slot(variable);
        if (slot >= 0) {
            m_is_bound[slot] = false;
            if (m_repeated_var) {
                m_is_bound[1] = false;
            }
        }

        auto state = std::move(m_stack.back());
        m_stack.pop_back();
        m_endpoints[0] = std::move(state.endpoints[0]);
        m_endpoints[1] = std::move(state.endpoints[1]);
        m_session = std::move(state.session);
        m_prepared_session.reset();
    }

    size_type interval_length(var_type variable) {
        const int slot = var_slot(variable);
        if (slot >= 0 && m_endpoints[slot].has_candidates) {
            return m_endpoints[slot].candidates.size();
        }
        return std::numeric_limits<size_type>::max();
    }

    uint64_t producer_cost(var_type variable) {
        const int slot = var_slot(variable);
        if (slot < 0) {
            return std::numeric_limits<uint64_t>::max() / 4;
        }
        const auto& other_term = (slot == 0 ? m_object : m_subject);
        if (!is_bound(other_term)) {
            return std::numeric_limits<uint64_t>::max() / 4;
        }
        if (m_endpoints[slot].has_candidates) {
            return std::max<uint64_t>(1, m_endpoints[slot].candidates.size());
        }
        return std::numeric_limits<uint64_t>::max() / 4;
    }

    bool requires_materialization(var_type variable) const {
        const int slot = var_slot(variable);
        if (slot < 0) {
            return false;
        }
        return !m_endpoints[slot].has_candidates && !m_endpoints[slot].exceeded_budget;
    }

    bool try_materialize(var_type variable, uint64_t budget, cgd::query::execution_context& context) {
        const int slot = var_slot(variable);
        if (slot < 0) {
            return false;
        }
        auto& ep = m_endpoints[slot];
        if (ep.has_candidates) {
            return true;
        }
        if (ep.exceeded_budget) {
            return false;
        }

        const auto& other_term = (slot == 0 ? m_object : m_subject);
        if (!is_bound(other_term)) {
            return false;
        }

        cgd::rpq::options options;
        options.context = &context;
        options.strategy = m_strategy;
        options.result_limit = budget == std::numeric_limits<uint64_t>::max() ? budget : budget + 1;

        const auto result = m_algorithm.query(term_for(m_subject), term_for(m_object), options);
        if (result.status == cgd::rpq::completion::timed_out) {
            context.mark_timed_out();
            ep.exceeded_budget = true;
            return false;
        }

        if (result.status == cgd::rpq::completion::result_limit_reached || result.pairs.size() > budget) {
            ep.exceeded_budget = true;
            return false;
        }

        ep.candidates.clear();
        ep.candidates.reserve(result.pairs.size());
        const bool subject_variable = matches(m_subject, variable);
        for (const auto& pair : result.pairs) {
            ep.candidates.push_back(subject_variable ? static_cast<value_type>(pair.first)
                                                     : static_cast<value_type>(pair.second));
        }
        std::sort(ep.candidates.begin(), ep.candidates.end());
        ep.candidates.erase(std::unique(ep.candidates.begin(), ep.candidates.end()), ep.candidates.end());
        ep.has_candidates = true;
        ep.exceeded_budget = false;
        return true;
    }

    void materialize(var_type variable, cgd::query::execution_context& context) {
        candidates(variable, context);
    }

    value_type next_candidate(var_type variable, bool first, value_type, cgd::query::execution_context& context) {
        const int slot = var_slot(variable);
        if (first && slot >= 0) {
            m_endpoints[slot].position = 0;
        }
        if (slot < 0) {
            return 0;
        }
        const auto& values = candidates(variable, context);
        auto& position = m_endpoints[slot].position;
        return position == values.size() ? 0 : values[position++];
    }

    bool supports(var_type variable, value_type candidate, cgd::query::execution_context& context) {
        m_prepared_session.reset();
        const bool subject_bound = is_bound(m_subject);
        const bool object_bound = is_bound(m_object);

        if (m_reachability == cgd::rpq::reachability_mode::bidirectional) {
            if (subject_bound && matches(m_object, variable)) {
                if (!m_bidi_session) {
                    m_bidi_session = std::make_unique<cgd::rpq::detail::bidirectional_session<index_type>>(
                        m_algorithm.index(), m_algorithm.machine(), m_strategy);
                }
                return m_bidi_session->contains(bound_value(m_subject), candidate, context);
            }
            if (object_bound && matches(m_subject, variable)) {
                if (!m_bidi_session) {
                    m_bidi_session = std::make_unique<cgd::rpq::detail::bidirectional_session<index_type>>(
                        m_algorithm.index(), m_algorithm.machine(), m_strategy);
                }
                return m_bidi_session->contains(candidate, bound_value(m_object), context);
            }
        }

        if (subject_bound && matches(m_object, variable)) {
            const int slot = var_slot(m_object.value);
            if (slot >= 0 && m_endpoints[slot].has_candidates) {
                const auto& values = m_endpoints[slot].candidates;
                return std::binary_search(values.begin(), values.end(), candidate);
            }
            return bound_session()->contains(candidate, context);
        }
        if (object_bound && matches(m_subject, variable)) {
            const int slot = var_slot(m_subject.value);
            if (slot >= 0 && m_endpoints[slot].has_candidates) {
                const auto& values = m_endpoints[slot].candidates;
                return std::binary_search(values.begin(), values.end(), candidate);
            }
            return bound_session()->contains(candidate, context);
        }
        if (!subject_bound && !object_bound) {
            const bool repeated_endpoint = matches(m_subject, variable) && matches(m_object, variable);
            if (repeated_endpoint || m_evaluation == path_evaluation::eager) {
                return supports_with_new_anchor(variable, candidate, context);
            }
            return true;
        }
        return false;
    }

    void candidate_done(var_type variable) {
        const int slot = var_slot(variable);
        if (slot >= 0) {
            m_endpoints[slot].position = 0;
        }
        if (m_session) {
            m_session->rewind();
        }
        m_prepared_session.reset();
    }

    bool is_leap_preferred(var_type variable) const {
        const int slot = var_slot(variable);
        if (slot < 0) {
            return false;
        }
        if (m_endpoints[slot].exceeded_budget) {
            return false;
        }
        const auto& other_term = (slot == 0 ? m_object : m_subject);
        return is_bound(other_term);
    }
};

} // namespace cgd::crpq::detail

#endif // CGD_CRPQ_DETAIL_PATH_CURSOR_HPP
