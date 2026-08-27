#ifndef CGD_LTJ_RESULTS_WRITER_HPP
#define CGD_LTJ_RESULTS_WRITER_HPP

#include <fstream>
#include <vector>
#include <cstdint>

namespace cgd::ltj::results {

template <class Cons> class writer {
  public:
    typedef uint64_t size_type;

  private:
    std::ofstream m_stream;
    size_type m_cnt = 0;

  public:
    writer(std::string& file) {
        m_stream.open(file, std::ios::binary);
    }

    inline void add(const std::vector<Cons>& val) {
        m_stream.write((char*)val.data(), sizeof(Cons) * val.size());
        ++m_cnt;
    };

    template <class Var> inline void add(const std::vector<std::pair<Var, Cons>>& val) {
        std::vector<Cons> values(val.size());
        for (const auto& pair : val) {
            values[pair.first] = pair.second;
        }
        m_stream.write((char*)values.data(), sizeof(Cons) * values.size());
        ++m_cnt;
    };

    inline size_type size() {
        return m_cnt;
    }

    inline void close() {
        m_stream.close();
    }

    void swap(writer& o) {
        std::swap(m_stream, o.m_stream);
        std::swap(m_cnt, o.m_cnt);
    }
};

} // namespace util

#endif // CGD_LTJ_RESULTS_WRITER_HPP
