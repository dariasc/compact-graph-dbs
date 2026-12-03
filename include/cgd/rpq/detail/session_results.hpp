#ifndef CGD_RPQ_DETAIL_SESSION_RESULTS_HPP
#define CGD_RPQ_DETAIL_SESSION_RESULTS_HPP

#include <cstddef>
#include <cstdint>
#include <vector>

#include <cgd/query/execution.hpp>

namespace cgd::rpq::detail {

class session_results {
  public:
    using value_type = uint64_t;

  private:
    std::vector<value_type> m_values;
    std::size_t m_position = 0;
    bool m_complete = false;

  public:
    void add(value_type value) {
        m_values.push_back(value);
    }

    template <class Expand> value_type next(cgd::query::execution_context& context, Expand&& expand) {
        while (m_position == m_values.size() && expand(context)) {
        }
        return m_position == m_values.size() ? 0 : m_values[m_position++];
    }

    template <class Accepted, class Expand>
    bool contains(value_type value, cgd::query::execution_context& context, Accepted&& accepted, Expand&& expand) {
        while (!accepted(value) && expand(context)) {
        }
        return accepted(value);
    }

    template <class Expand> bool has_any(cgd::query::execution_context& context, Expand&& expand) {
        while (m_values.empty() && expand(context)) {
        }
        return !m_values.empty();
    }

    bool complete() const {
        return m_complete;
    }

    std::size_t size() const {
        return m_values.size();
    }

    void mark_complete() {
        m_complete = true;
    }

    void rewind() {
        m_position = 0;
    }
};

} // namespace cgd::rpq::detail

#endif // CGD_RPQ_DETAIL_SESSION_RESULTS_HPP
