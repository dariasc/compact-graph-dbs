#ifndef CGD_RPQ_SESSION_HPP
#define CGD_RPQ_SESSION_HPP

#include <cstdint>
#include <memory>
#include <utility>

#include <cgd/query/execution.hpp>
#include <cgd/rpq/automaton.hpp>
#include <cgd/rpq/backends/capabilities.hpp>
#include <cgd/rpq/detail/nodewise_session.hpp>
#include <cgd/rpq/detail/wavelet_frontier.hpp>
#include <cgd/rpq/detail/wavelet_session.hpp>
#include <cgd/rpq/evaluation.hpp>

namespace cgd::rpq {

// Evaluator-neutral, resumable traversal anchored at one RPQ endpoint.
template <class Index> class session {
  public:
    using index_type = Index;
    using value_type = uint64_t;

  private:
    struct empty_session {
        value_type next(cgd::query::execution_context&) {
            return 0;
        }

        bool contains(value_type, cgd::query::execution_context&) {
            return false;
        }

        bool has_any(cgd::query::execution_context&) {
            return false;
        }

        bool complete() const {
            return true;
        }

        void rewind() {}
    };

    struct implementation {
        virtual ~implementation() = default;
        virtual value_type next(cgd::query::execution_context& context) = 0;
        virtual bool contains(value_type value, cgd::query::execution_context& context) = 0;
        virtual bool has_any(cgd::query::execution_context& context) = 0;
        virtual bool complete() const = 0;
        virtual void rewind() = 0;
    };

    template <class Session> struct implementation_model final : implementation {
        Session value;

        template <class... Args> explicit implementation_model(Args&&... args) : value(std::forward<Args>(args)...) {}

        value_type next(cgd::query::execution_context& context) override {
            return value.next(context);
        }

        bool contains(value_type candidate, cgd::query::execution_context& context) override {
            return value.contains(candidate, context);
        }

        bool has_any(cgd::query::execution_context& context) override {
            return value.has_any(context);
        }

        bool complete() const override {
            return value.complete();
        }

        void rewind() override {
            value.rewind();
        }
    };

    std::unique_ptr<implementation> m_implementation;
    evaluation m_strategy;

    template <class Session, class... Args> void emplace(Args&&... args) {
        m_implementation = std::make_unique<implementation_model<Session>>(std::forward<Args>(args)...);
    }

  public:
    session(index_type& index, const cgd::rpq::automaton& machine, cgd::rpq::direction direction, value_type anchor,
            evaluation strategy = evaluation::nodewise)
        : m_strategy(strategy) {
        detail::validate_evaluation<index_type>(strategy);

        if (anchor == 0 || !detail::contains_node(index, anchor)) {
            emplace<empty_session>();
            return;
        }
        if (strategy == evaluation::nodewise) {
            emplace<detail::nodewise_session<index_type>>(index, machine, direction, anchor);
            return;
        }

        if constexpr (detail::supports_wavelet_evaluation_v<index_type>) {
            if (strategy == evaluation::selective) {
                using session_type = detail::wavelet_session<index_type, detail::wavelet_node_frontier,
                                                             detail::selective_ring_expansion::enabled>;
                emplace<session_type>(index, machine, direction, anchor);
                return;
            }

            if constexpr (detail::supports_batched_evaluation_v<index_type>) {
                using session_type = detail::wavelet_session<index_type, detail::batched_wavelet_frontier,
                                                             detail::selective_ring_expansion::disabled>;
                emplace<session_type>(index, machine, direction, anchor);
                return;
            }
        }

        throw std::invalid_argument("invalid RPQ session evaluation mode");
    }

    template <class Algorithm>
    session(Algorithm& algorithm, cgd::rpq::direction direction, value_type anchor,
            evaluation strategy = evaluation::nodewise)
        : session(algorithm.index(), algorithm.machine(), direction, anchor, strategy) {}

    session(const session&) = delete;
    session& operator=(const session&) = delete;
    session(session&&) noexcept = default;
    session& operator=(session&&) noexcept = default;

    value_type next(cgd::query::execution_context& context) {
        return m_implementation->next(context);
    }

    bool contains(value_type value, cgd::query::execution_context& context) {
        return m_implementation->contains(value, context);
    }

    bool has_any(cgd::query::execution_context& context) {
        return m_implementation->has_any(context);
    }

    bool complete() const {
        return m_implementation->complete();
    }

    void rewind() {
        m_implementation->rewind();
    }

    evaluation strategy() const {
        return m_strategy;
    }
};

} // namespace cgd::rpq

#endif // CGD_RPQ_SESSION_HPP
