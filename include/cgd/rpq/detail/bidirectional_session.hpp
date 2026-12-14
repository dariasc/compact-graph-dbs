#ifndef CGD_RPQ_DETAIL_BIDIRECTIONAL_SESSION_HPP
#define CGD_RPQ_DETAIL_BIDIRECTIONAL_SESSION_HPP

#include <cstdint>
#include <deque>

#include <absl/container/flat_hash_map.h>

#include <cgd/query/execution.hpp>
#include <cgd/rpq/automaton.hpp>
#include <cgd/rpq/backends/capabilities.hpp>
#include <cgd/rpq/backends/index.hpp>
#include <cgd/rpq/backends/ring_wavelet.hpp>
#include <cgd/rpq/detail/algorithm_nodewise.hpp>
#include <cgd/rpq/detail/wavelet_frontier.hpp>
#include <cgd/rpq/evaluation.hpp>

namespace cgd::rpq::detail {

template <class Index> class bidirectional_session {
  public:
    using index_type = Index;
    using value_type = uint64_t;

  private:
    index_type* m_index;
    index_view<index_type> m_view;
    const cgd::rpq::automaton* m_machine;
    evaluation m_strategy;

    value_type m_source = 0;
    value_type m_target = 0;

    absl::flat_hash_map<value_type, uint64_t> m_forward_seen;
    std::deque<product_state> m_forward_frontier;
    std::size_t m_forward_accepted = 0;

    absl::flat_hash_map<value_type, uint64_t> m_backward_seen;
    std::deque<product_state> m_backward_frontier;
    std::size_t m_backward_accepted = 0;

    bool m_matched = false;

    bool expand_one_forward() {
        if (m_forward_frontier.empty()) {
            return false;
        }
        const auto current = m_forward_frontier.front();
        m_forward_frontier.pop_front();

        auto enqueue_state = [this](value_type node, uint64_t states) {
            if (states == 0) {
                return true;
            }
            auto entry = m_forward_seen.emplace(node, 0).first;
            const bool was_accepted = m_machine->accepts_forward(entry->second);
            states &= ~entry->second;
            if (states == 0) {
                return true;
            }
            entry->second |= states;
            if (!was_accepted && m_machine->accepts_forward(entry->second)) {
                ++m_forward_accepted;
            }

            auto bwd_it = m_backward_seen.find(node);
            if (bwd_it != m_backward_seen.end() && (states & bwd_it->second) != 0) {
                m_matched = true;
            }

            m_forward_frontier.push_back(product_state{node, states});
            return true;
        };

        if constexpr (supports_wavelet_evaluation_v<index_type>) {
            if (m_strategy == evaluation::selective || m_strategy == evaluation::batched) {
                auto target_allow = [](uint32_t, uint64_t, uint64_t) {
                    return true;
                };
                auto emit = [&](uint64_t node, uint64_t states) {
                    enqueue_state(node, states);
                };
                wavelet_node_frontier::expand<ring_wavelet_access<index_type>, index_type,
                                              traversal_direction::forward>(
                    *m_index, *m_machine, current, target_allow, emit);
                return true;
            }
        }

        expand_nodewise_direction<traversal_direction::forward, predicate_direction::forward>(
            *m_index, m_view, *m_machine, current, enqueue_state);
        expand_nodewise_direction<traversal_direction::forward, predicate_direction::inverse>(
            *m_index, m_view, *m_machine, current, enqueue_state);
        return true;
    }

    bool expand_one_backward() {
        if (m_backward_frontier.empty()) {
            return false;
        }
        const auto current = m_backward_frontier.front();
        m_backward_frontier.pop_front();

        auto enqueue_state = [this](value_type node, uint64_t states) {
            if (states == 0) {
                return true;
            }
            auto entry = m_backward_seen.emplace(node, 0).first;
            const bool was_accepted = m_machine->accepts_backward(entry->second);
            states &= ~entry->second;
            if (states == 0) {
                return true;
            }
            entry->second |= states;
            if (!was_accepted && m_machine->accepts_backward(entry->second)) {
                ++m_backward_accepted;
            }

            auto fwd_it = m_forward_seen.find(node);
            if (fwd_it != m_forward_seen.end() && (states & fwd_it->second) != 0) {
                m_matched = true;
            }

            m_backward_frontier.push_back(product_state{node, states});
            return true;
        };

        if constexpr (supports_wavelet_evaluation_v<index_type>) {
            if (m_strategy == evaluation::selective || m_strategy == evaluation::batched) {
                auto target_allow = [](uint32_t, uint64_t, uint64_t) {
                    return true;
                };
                auto emit = [&](uint64_t node, uint64_t states) {
                    enqueue_state(node, states);
                };
                wavelet_node_frontier::expand<ring_wavelet_access<index_type>, index_type,
                                              traversal_direction::backward>(
                    *m_index, *m_machine, current, target_allow, emit);
                return true;
            }
        }

        expand_nodewise_direction<traversal_direction::backward, predicate_direction::forward>(
            *m_index, m_view, *m_machine, current, enqueue_state);
        expand_nodewise_direction<traversal_direction::backward, predicate_direction::inverse>(
            *m_index, m_view, *m_machine, current, enqueue_state);
        return true;
    }

  private:
    void init_source(value_type source) {
        m_source = source;
        m_forward_seen.clear();
        m_forward_frontier.clear();
        m_forward_accepted = 0;

        if (source == 0 || !contains_node(*m_index, source)) {
            return;
        }

        const auto states = m_machine->initial_states();
        if (states == 0) {
            return;
        }

        m_forward_seen.emplace(source, states);
        if (m_machine->accepts_forward(states)) {
            ++m_forward_accepted;
        }
        m_forward_frontier.push_back(product_state{source, states});

        auto bwd_it = m_backward_seen.find(source);
        if (bwd_it != m_backward_seen.end() && (states & bwd_it->second) != 0) {
            m_matched = true;
        }
    }

    void init_target(value_type target) {
        m_target = target;
        m_backward_seen.clear();
        m_backward_frontier.clear();
        m_backward_accepted = 0;

        if (target == 0 || !contains_node(*m_index, target)) {
            return;
        }

        const auto states = m_machine->final_states();
        if (states == 0) {
            return;
        }

        m_backward_seen.emplace(target, states);
        if (m_machine->accepts_backward(states)) {
            ++m_backward_accepted;
        }
        m_backward_frontier.push_back(product_state{target, states});

        auto fwd_it = m_forward_seen.find(target);
        if (fwd_it != m_forward_seen.end() && (states & fwd_it->second) != 0) {
            m_matched = true;
        }
    }

  public:
    bidirectional_session(index_type& index, const cgd::rpq::automaton& machine,
                          evaluation strategy = evaluation::nodewise)
        : m_index(&index), m_view(index), m_machine(&machine), m_strategy(strategy) {
        validate_evaluation<index_type>(strategy);
    }

    evaluation strategy() const noexcept {
        return m_strategy;
    }

    value_type source() const noexcept {
        return m_source;
    }

    value_type target() const noexcept {
        return m_target;
    }

    std::size_t probe_forward(value_type source, std::size_t max_accepted, std::size_t max_steps,
                              cgd::query::execution_context& context) {
        if (source != m_source || m_forward_seen.empty()) {
            m_matched = false;
            init_source(source);
        }
        std::size_t steps = 0;
        while (!m_forward_frontier.empty() && m_forward_accepted < max_accepted && steps < max_steps &&
               !context.expired()) {
            expand_one_forward();
            ++steps;
        }
        return steps;
    }

    std::size_t probe_backward(value_type target, std::size_t max_accepted, std::size_t max_steps,
                               cgd::query::execution_context& context) {
        if (target != m_target || m_backward_seen.empty()) {
            m_matched = false;
            init_target(target);
        }
        std::size_t steps = 0;
        while (!m_backward_frontier.empty() && m_backward_accepted < max_accepted && steps < max_steps &&
               !context.expired()) {
            expand_one_backward();
            ++steps;
        }
        return steps;
    }

    bool forward_complete() const noexcept {
        return m_forward_frontier.empty();
    }

    bool backward_complete() const noexcept {
        return m_backward_frontier.empty();
    }

    std::size_t forward_accepted() const noexcept {
        return m_forward_accepted;
    }

    std::size_t backward_accepted() const noexcept {
        return m_backward_accepted;
    }

    std::size_t forward_frontier_size() const noexcept {
        return m_forward_frontier.size();
    }

    std::size_t backward_frontier_size() const noexcept {
        return m_backward_frontier.size();
    }

    bool contains_forward_only(value_type target) const {
        const auto it = m_forward_seen.find(target);
        return it != m_forward_seen.end() && m_machine->accepts_forward(it->second);
    }

    bool contains_backward_only(value_type source) const {
        const auto it = m_backward_seen.find(source);
        return it != m_backward_seen.end() && m_machine->accepts_backward(it->second);
    }

    void reset(value_type source, value_type target) {
        m_source = source;
        m_target = target;
        m_forward_seen.clear();
        m_forward_frontier.clear();
        m_backward_seen.clear();
        m_backward_frontier.clear();
        m_matched = false;

        init_source(source);
        init_target(target);
    }

    void reset_source(value_type source) {
        m_source = source;
        m_forward_seen.clear();
        m_forward_frontier.clear();
        m_matched = false;
        init_source(source);
    }

    void reset_target(value_type target) {
        m_target = target;
        m_backward_seen.clear();
        m_backward_frontier.clear();
        m_matched = false;
        init_target(target);
    }

    bool contains(value_type source, value_type target, cgd::query::execution_context& context) {
        if (source == 0 || target == 0) {
            return false;
        }

        const bool source_changed = (source != m_source || m_forward_seen.empty());
        const bool target_changed = (target != m_target || m_backward_seen.empty());

        if (source_changed && target_changed) {
            m_source = source;
            m_target = target;
            m_forward_seen.clear();
            m_forward_frontier.clear();
            m_backward_seen.clear();
            m_backward_frontier.clear();
            m_matched = false;

            init_source(source);
            init_target(target);
        } else if (source_changed) {
            m_matched = false;
            init_source(source);
        } else if (target_changed) {
            m_matched = false;
            init_target(target);
        }

        if (m_matched) {
            return true;
        }

        bool forward_turn = true;
        while (!m_matched && !m_forward_frontier.empty() && !m_backward_frontier.empty()) {
            if (context.expired()) {
                return false;
            }

            if (forward_turn) {
                expand_one_forward();
            } else {
                expand_one_backward();
            }
            forward_turn = !forward_turn;

            if (m_matched) {
                return true;
            }
        }

        return m_matched;
    }

};

} // namespace cgd::rpq::detail

#endif // CGD_RPQ_DETAIL_BIDIRECTIONAL_SESSION_HPP
