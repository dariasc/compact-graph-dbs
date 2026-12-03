#ifndef CGD_CLTJ_DETAIL_DYNAMIC_ARRAY_HPP
#define CGD_CLTJ_DETAIL_DYNAMIC_ARRAY_HPP

#include <adaptive/array/array_vector.hpp>
#include <sdsl/structure_tree.hpp>
#include <sdsl/util.hpp>

#include <cstdint>
#include <iostream>
#include <string>
#include <utility>
#include <vector>

namespace cgd::cltj::detail {

class dyn_array {
  public:
    typedef uint64_t size_type;
    typedef uint64_t value_type;

  private:
    static constexpr uint32_t default_width = 64;

    uint32_t m_width = default_width;
    mutable adaptive::array_vector<> m_values{default_width};

    std::vector<value_type> values() const {
        std::vector<value_type> data(size());
        for (size_type i = 0; i < size(); ++i) {
            data[i] = m_values.access(i);
        }
        return data;
    }

    void assign(const value_type* data, size_type n, uint32_t width) {
        m_width = width;
        m_values = n == 0 ? adaptive::array_vector<>(width) : adaptive::array_vector<>(data, n, width);
    }

    void copy(const dyn_array& o) {
        auto data = o.values();
        assign(data.data(), data.size(), o.m_width);
    }

  public:
    dyn_array() = default;

    explicit dyn_array(uint32_t width) : m_width(width), m_values(width) {}

    dyn_array(uint64_t* data, size_type n, uint32_t width) : m_width(width), m_values(data, n, width) {}

    size_type size() const {
        return m_values.size();
    }

    value_type access(size_type i) const {
        return m_values.access(i);
    }

    value_type operator[](size_type i) const {
        return access(i);
    }

    void insert(size_type i, value_type v) {
        m_values.insert(i, v);
    }

    void remove(size_type i) {
        m_values.erase(i);
    }

    void set(size_type i, value_type v) {
        m_values.write(i, v);
    }

    dyn_array(const dyn_array& o) {
        copy(o);
    }

    dyn_array(dyn_array&& o) noexcept = default;

    dyn_array& operator=(const dyn_array& o) {
        if (this != &o) {
            copy(o);
        }
        return *this;
    }

    dyn_array& operator=(dyn_array&& o) noexcept = default;

    void swap(dyn_array& o) {
        std::swap(m_width, o.m_width);
        std::swap(m_values, o.m_values);
    }

    size_type serialize(std::ostream& out, sdsl::structure_tree_node* v = nullptr, std::string name = "") const {
        sdsl::structure_tree_node* child = sdsl::structure_tree::add_child(v, name, sdsl::util::class_name(*this));
        const size_type n = size();
        const auto data = values();
        const size_type written_bytes = sizeof(m_width) + sizeof(n) + n * sizeof(value_type);

        out.write(reinterpret_cast<const char*>(&m_width), sizeof(m_width));
        out.write(reinterpret_cast<const char*>(&n), sizeof(n));
        if (!data.empty()) {
            out.write(reinterpret_cast<const char*>(data.data()), n * sizeof(value_type));
        }

        sdsl::structure_tree::add_size(child, written_bytes);
        return written_bytes;
    }

    void load(std::istream& in) {
        size_type n = 0;
        in.read(reinterpret_cast<char*>(&m_width), sizeof(m_width));
        in.read(reinterpret_cast<char*>(&n), sizeof(n));
        std::vector<value_type> data(n);
        if (!data.empty()) {
            in.read(reinterpret_cast<char*>(data.data()), n * sizeof(value_type));
        }
        assign(data.data(), n, m_width);
    }
};

} // namespace dyn_cds

#endif // CGD_CLTJ_DETAIL_DYNAMIC_ARRAY_HPP
