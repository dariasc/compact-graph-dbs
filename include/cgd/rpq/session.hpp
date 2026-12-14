#ifndef CGD_RPQ_SESSION_HPP
#define CGD_RPQ_SESSION_HPP

#include <cstdint>
#include <type_traits>
#include <utility>
#include <variant>

#include <cgd/query/execution.hpp>
#include <cgd/rpq/automaton.hpp>
#include <cgd/rpq/backends/capabilities.hpp>
#include <cgd/rpq/detail/nodewise_session.hpp>
#include <cgd/rpq/detail/wavelet_frontier.hpp>
#include <cgd/rpq/detail/wavelet_session.hpp>
#include <cgd/rpq/evaluation.hpp>

namespace cgd::rpq {

namespace detail {

struct session_empty {
    using value_type = uint64_t;

    value_type next(cgd::query::execution_context&) {
        return 0;
    }

    bool contains(value_type, cgd::query::execution_context&) {
        return false;
    }

    bool has_any(cgd::query::execution_context&) {
        return false;
    }

    bool probe_step(cgd::query::execution_context&) {
        return false;
    }

    bool peek_accepted(value_type) const {
        return false;
    }

    std::size_t frontier_size() const {
        return 0;
    }

    bool complete() const {
        return true;
    }

    std::size_t size() const {
        return 0;
    }

    void rewind() {}
};

template <class Index, class = void>
struct session_variant_type;

template <class Index>
struct session_variant_type<Index, std::enable_if_t<!supports_wavelet_evaluation_v<Index>>> {
    using type = std::variant<session_empty, nodewise_session<Index>>;
};

template <class Index>
struct session_variant_type<Index, std::enable_if_t<supports_wavelet_evaluation_v<Index> && !supports_batched_evaluation_v<Index>>> {
    using selective_type = wavelet_session<Index, wavelet_node_frontier>;
    using type = std::variant<session_empty, nodewise_session<Index>, selective_type>;
};

template <class Index>
struct session_variant_type<Index, std::enable_if_t<supports_wavelet_evaluation_v<Index> && supports_batched_evaluation_v<Index>>> {
    using selective_type = wavelet_session<Index, wavelet_node_frontier>;
    using batched_type = wavelet_session<Index, batched_wavelet_frontier>;
    using type = std::variant<session_empty, nodewise_session<Index>, selective_type, batched_type>;
};

template <class Index>
using session_variant = typename session_variant_type<Index>::type;

} // namespace detail

// Evaluator-neutral, resumable traversal anchored at one RPQ endpoint.
template <class Index> class session {
  public:
    using index_type = Index;
    using value_type = uint64_t;

  private:
    using empty_session = detail::session_empty;
    using storage_type = detail::session_variant<index_type>;

    storage_type m_storage;
    evaluation m_strategy;

    template <class Session, class... Args> void emplace(Args&&... args) {
        m_storage.template emplace<Session>(std::forward<Args>(args)...);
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
                using session_type = detail::wavelet_session<index_type, detail::wavelet_node_frontier>;
                emplace<session_type>(index, machine, direction, anchor);
                return;
            }

            if constexpr (detail::supports_batched_evaluation_v<index_type>) {
                using session_type = detail::wavelet_session<index_type, detail::batched_wavelet_frontier>;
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
        return std::visit([&context](auto& s) { return s.next(context); }, m_storage);
    }

    bool contains(value_type value, cgd::query::execution_context& context) {
        return std::visit([value, &context](auto& s) { return s.contains(value, context); }, m_storage);
    }

    bool has_any(cgd::query::execution_context& context) {
        return std::visit([&context](auto& s) { return s.has_any(context); }, m_storage);
    }

    bool probe_step(cgd::query::execution_context& context) {
        return std::visit([&context](auto& s) { return s.probe_step(context); }, m_storage);
    }

    bool peek_accepted(value_type value) const {
        return std::visit([value](const auto& s) { return s.peek_accepted(value); }, m_storage);
    }

    std::size_t frontier_size() const {
        return std::visit([](const auto& s) { return s.frontier_size(); }, m_storage);
    }

    bool complete() const {
        return std::visit([](const auto& s) { return s.complete(); }, m_storage);
    }

    std::size_t size() const {
        return std::visit([](const auto& s) { return s.size(); }, m_storage);
    }

    void rewind() {
        std::visit([](auto& s) { s.rewind(); }, m_storage);
    }

    evaluation strategy() const {
        return m_strategy;
    }
};

} // namespace cgd::rpq

#endif // CGD_RPQ_SESSION_HPP
