#ifndef CLTJ_RESULTS_COLLECTOR_HPP
#define CLTJ_RESULTS_COLLECTOR_HPP

#include <cstdint>
#include <vector>

namespace util {

template <class Type> class results_collector {
  public:
    typedef Type value_type;
    typedef uint64_t size_type;
    constexpr static size_type buckets = (1ULL << 20);

  private:
    std::vector<value_type> m_results;
    size_type m_cnt = 0;

  public:
    results_collector() : m_results(buckets) {}

    inline void add(const value_type& val) {
        m_results[(m_cnt & (buckets - 1))] = val;
        ++m_cnt;
    }

    inline value_type operator[](const size_type i) {
        return m_results[i];
    }

    inline size_type size() {
        return m_cnt;
    }

    inline void clear() {
        m_cnt = 0;
    }

    void swap(results_collector& o) {
        m_results.swap(o.m_results);
        std::swap(m_cnt, o.m_cnt);
    }
};

} // namespace util

#endif // CLTJ_RESULTS_COLLECTOR_HPP
