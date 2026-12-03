#ifndef CGD_CLTJ_DETAIL_DYNAMIC_LOUDS_HPP
#define CGD_CLTJ_DETAIL_DYNAMIC_LOUDS_HPP

#include <adaptive/array/array_vector.hpp>
#include <adaptive/bit_vector/bit_vector.hpp>
#include <sdsl/structure_tree.hpp>
#include <sdsl/util.hpp>

#include <algorithm>
#include <cstdint>
#include <iostream>
#include <string>
#include <utility>
#include <vector>

namespace cgd::cltj::detail {

class dyn_louds {
  public:
    typedef uint64_t size_type;
    typedef uint64_t value_type;

  private:
    typedef adaptive::bit_vector<> bit_vector_type;
    typedef adaptive::array_vector<> array_type;

    static constexpr size_type word_bits = 64;
    static constexpr uint32_t default_width = 64;

    uint32_t m_width = default_width;
    mutable bit_vector_type m_bits;
    mutable array_type m_ids{default_width};

    static size_type word_count(size_type n) {
        return (n + word_bits - 1) / word_bits;
    }

    std::vector<uint64_t> words() const {
        std::vector<uint64_t> data(word_count(size()), 0);
        if (!data.empty()) {
            m_bits.read(0, size(), data.data(), 0);
        }
        return data;
    }

    void assign_bits(const uint64_t* data, size_type n) {
        if (n == 0) {
            m_bits = bit_vector_type();
            return;
        }
        m_bits = bit_vector_type(data, n);
    }

    std::vector<value_type> ids() const {
        std::vector<value_type> data(size());
        for (size_type i = 0; i < size(); ++i) {
            data[i] = m_ids.access(i);
        }
        return data;
    }

    void assign_ids(const value_type* data, size_type n, uint32_t width) {
        m_width = width;
        m_ids = n == 0 ? array_type(width) : array_type(data, n, width);
    }

    void copy(const dyn_louds& o) {
        auto bit_data = o.words();
        auto id_data = o.ids();
        assign_bits(bit_data.data(), o.size());
        assign_ids(id_data.data(), id_data.size(), o.m_width);
    }

    bool bit_at(size_type i) const {
        return m_bits.access(i);
    }

  public:
    dyn_louds() = default;

    explicit dyn_louds(uint32_t width) : m_width(width), m_ids(width) {}

    dyn_louds(uint64_t* data, uint64_t* id_data, size_type n, uint32_t width)
        : m_width(width), m_ids(id_data, n, width) {
        assign_bits(data, n);
    }

    size_type size() const {
        return m_ids.size();
    }

    std::pair<bool, value_type> access(size_type i) const {
        return {bit_at(i), m_ids.access(i)};
    }

    value_type operator[](size_type i) const {
        return m_ids.access(i);
    }

    void split() {}

    void flatten() {}

    void insert(size_type i, value_type bit, value_type v, bool first) {
        m_ids.insert(i, v);
        m_bits.insert(!bit && first ? i + 1 : i, bit != 0);
    }

    void remove(size_type i, bool more) {
        const bool removed_bit = bit_at(i);
        m_ids.erase(i);
        m_bits.erase(i);
        if (removed_bit && more && i < size()) {
            m_bits.write(i, true);
        }
    }

    void set(size_type i, value_type v) {
        m_bits.write(i, v != 0);
    }

    size_type rank(size_type i) const {
        return m_bits.rank1(i);
    }

    size_type select(size_type i) const {
        return m_bits.select1(i);
    }

    size_type next(size_type i) const {
        if (i >= size()) {
            return static_cast<size_type>(-1);
        }
        return static_cast<size_type>(m_bits.next1(i));
    }

    std::pair<value_type, size_type> next(size_type i, size_type j, value_type c) const {
        if (i > j || i >= size()) {
            return {0, j + 1};
        }
        const size_type end = std::min(j, size() - 1);
        for (size_type p = i; p <= end; ++p) {
            const value_type value = m_ids.access(p);
            if (value >= c) {
                return {value, p};
            }
        }
        return {0, j + 1};
    }

    void swap(dyn_louds& o) {
        std::swap(m_width, o.m_width);
        std::swap(m_bits, o.m_bits);
        std::swap(m_ids, o.m_ids);
    }

    dyn_louds(const dyn_louds& o) {
        copy(o);
    }

    dyn_louds(dyn_louds&& o) noexcept = default;

    dyn_louds& operator=(const dyn_louds& o) {
        if (this != &o) {
            copy(o);
        }
        return *this;
    }

    dyn_louds& operator=(dyn_louds&& o) noexcept = default;

    size_type serialize(std::ostream& out, sdsl::structure_tree_node* v = nullptr, std::string name = "") const {
        sdsl::structure_tree_node* child = sdsl::structure_tree::add_child(v, name, sdsl::util::class_name(*this));
        const size_type n = size();
        auto bit_words = words();
        auto id_data = ids();
        const size_type written_bytes =
            sizeof(m_width) + sizeof(n) + bit_words.size() * sizeof(uint64_t) + id_data.size() * sizeof(value_type);

        out.write(reinterpret_cast<const char*>(&m_width), sizeof(m_width));
        out.write(reinterpret_cast<const char*>(&n), sizeof(n));
        if (!bit_words.empty()) {
            out.write(reinterpret_cast<const char*>(bit_words.data()), bit_words.size() * sizeof(uint64_t));
        }
        if (!id_data.empty()) {
            out.write(reinterpret_cast<const char*>(id_data.data()), id_data.size() * sizeof(value_type));
        }

        sdsl::structure_tree::add_size(child, written_bytes);
        return written_bytes;
    }

    void load(std::istream& in) {
        size_type n = 0;
        in.read(reinterpret_cast<char*>(&m_width), sizeof(m_width));
        in.read(reinterpret_cast<char*>(&n), sizeof(n));

        std::vector<uint64_t> bit_words(word_count(n), 0);
        if (!bit_words.empty()) {
            in.read(reinterpret_cast<char*>(bit_words.data()), bit_words.size() * sizeof(uint64_t));
        }

        std::vector<value_type> id_data(n);
        if (!id_data.empty()) {
            in.read(reinterpret_cast<char*>(id_data.data()), id_data.size() * sizeof(value_type));
        }
        assign_bits(bit_words.data(), n);
        assign_ids(id_data.data(), n, m_width);
    }

    bool check() const {
        return m_ids.size() == m_bits.size();
    }

    bool check_last() const {
        return check();
    }

    bool check_leaves() const {
        return true;
    }

    void check_print() const {}

    void check_last_print() const {}
};

} // namespace dyn_cds

#endif // CGD_CLTJ_DETAIL_DYNAMIC_LOUDS_HPP
