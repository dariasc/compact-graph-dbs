#ifndef CGD_QUERY_EXECUTION_HPP
#define CGD_QUERY_EXECUTION_HPP

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <utility>

namespace cgd::query {

enum class completion { complete, result_limit_reached, timed_out };

struct execution_options {
    using clock_type = std::chrono::steady_clock;

    uint64_t result_limit = 0;
    std::optional<clock_type::time_point> deadline;

    static execution_options with_timeout(uint64_t limit, uint64_t timeout_seconds) {
        execution_options options;
        options.result_limit = limit;
        if (timeout_seconds != 0) {
            options.deadline = clock_type::now() + std::chrono::seconds(timeout_seconds);
        }
        return options;
    }
};

class execution_context {
  public:
    using clock_type = execution_options::clock_type;

  private:
    static constexpr uint32_t check_interval_mask = 0x7F;

    execution_options m_options;
    completion m_completion = completion::complete;
    uint32_t m_check_ticks = 0;

  public:
    explicit execution_context(execution_options options = {}) : m_options(std::move(options)) {}

    bool expired() {
        if (m_completion != completion::complete) {
            return m_completion == completion::timed_out;
        }
        if (!m_options.deadline) {
            return false;
        }
        if ((m_check_ticks++ & check_interval_mask) == 0) {
            if (clock_type::now() >= *m_options.deadline) {
                m_completion = completion::timed_out;
                return true;
            }
        }
        return false;
    }

    bool should_stop(std::size_t result_count) {
        if (m_completion != completion::complete) {
            return true;
        }
        if (m_options.result_limit != 0 && result_count >= m_options.result_limit) {
            m_completion = completion::result_limit_reached;
            return true;
        }
        return expired();
    }

    void mark_timed_out() {
        m_completion = completion::timed_out;
    }

    bool has_result_limit() const {
        return m_options.result_limit != 0;
    }

    completion status() const {
        return m_completion;
    }
};

} // namespace cgd::query

#endif // CGD_QUERY_EXECUTION_HPP
