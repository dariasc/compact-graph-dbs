#ifndef CGD_LTJ_RESULTS_PRINTER_HPP
#define CGD_LTJ_RESULTS_PRINTER_HPP

#include <vector>
#include <cstdint>
#include <iostream>

namespace cgd::ltj::results {

template <class Cons> class printer {
  public:
    typedef uint64_t size_type;

  private:
    size_type m_cnt = 0;

  public:
    printer() = default;

    inline void add(const std::vector<Cons>& val) {
        ++m_cnt;
        std::cout << "        [" << m_cnt << "] ";
        for (const auto& v : val) {
            std::cout << v << ";";
        }
        std::cout << std::endl;
    };

    template <class Var> inline void add(const std::vector<std::pair<Var, Cons>>& val) {
        ++m_cnt;
        std::vector<Cons> values(val.size());
        std::cout << "        [" << m_cnt << "] ";
        for (const auto& pair : val) {
            values[pair.first] = pair.second;
        }
        for (const auto& v : values) {
            std::cout << v << ";";
        }
        std::cout << std::endl;
    };

    void clear() {
        m_cnt = 0;
    }

    inline size_type size() {
        return m_cnt;
    }

    void swap(printer& o) {
        std::swap(m_cnt, o.m_cnt);
    }
};

} // namespace util

#endif // CGD_LTJ_RESULTS_PRINTER_HPP
