#ifndef CGD_CRPQ_DETAIL_FIXED_ORDERING_HPP
#define CGD_CRPQ_DETAIL_FIXED_ORDERING_HPP

#include <cstddef>
#include <utility>
#include <vector>

namespace cgd::crpq::detail {

template <class Var> class fixed_ordering {
  public:
    using var_type = Var;
    using size_type = std::size_t;

  private:
    std::vector<var_type> m_variables;
    size_type m_position = 0;

  public:
    fixed_ordering() = default;

    explicit fixed_ordering(std::vector<var_type> variables) : m_variables(std::move(variables)) {}

    var_type next() {
        return m_variables.at(m_position++);
    }

    void down() {}
    void up() {}

    void done() {
        --m_position;
    }

    size_type size() const {
        return m_variables.size();
    }
};

} // namespace cgd::crpq::detail

#endif // CGD_CRPQ_DETAIL_FIXED_ORDERING_HPP
