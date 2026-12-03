#ifndef CGD_CLTJ_DETAIL_DYNAMIC_BIT_VECTOR_HPP
#define CGD_CLTJ_DETAIL_DYNAMIC_BIT_VECTOR_HPP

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

class dyn_bit_vector {
  public:
    typedef uint64_t size_type;
    typedef uint64_t value_type;

  private:
    typedef adaptive::bit_vector<> bit_vector_type;

    static constexpr size_type word_bits = 64;
    mutable bit_vector_type m_bits;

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

    void assign(const uint64_t* data, size_type n) {
        if (n == 0) {
            m_bits = bit_vector_type();
            return;
        }
        m_bits = bit_vector_type(data, n);
    }

    void copy(const dyn_bit_vector& o) {
        auto data = o.words();
        assign(data.data(), o.size());
    }

  public:
    dyn_bit_vector() = default;

    dyn_bit_vector(uint64_t* data, size_type n) {
        assign(data, n);
    }

    size_type size() const {
        return m_bits.size();
    }

    value_type access(size_type i) const {
        return m_bits.access(i);
    }

    value_type operator[](size_type i) const {
        return access(i);
    }

    void insert(size_type i, value_type v) {
        m_bits.insert(i, v != 0);
    }

    value_type remove(size_type i) {
        return -m_bits.erase(i);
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

    dyn_bit_vector(const dyn_bit_vector& o) {
        copy(o);
    }

    dyn_bit_vector(dyn_bit_vector&& o) = default;

    dyn_bit_vector& operator=(const dyn_bit_vector& o) {
        if (this != &o) {
            copy(o);
        }
        return *this;
    }

    dyn_bit_vector& operator=(dyn_bit_vector&& o) = default;

    void swap(dyn_bit_vector& o) {
        std::swap(m_bits, o.m_bits);
    }

    size_type serialize(std::ostream& out, sdsl::structure_tree_node* v = nullptr, std::string name = "") const {
        sdsl::structure_tree_node* child = sdsl::structure_tree::add_child(v, name, sdsl::util::class_name(*this));
        const size_type n = size();
        auto data = words();
        const size_type written_bytes = sizeof(n) + data.size() * sizeof(uint64_t);

        out.write(reinterpret_cast<const char*>(&n), sizeof(n));
        if (!data.empty()) {
            out.write(reinterpret_cast<const char*>(data.data()), data.size() * sizeof(uint64_t));
        }

        sdsl::structure_tree::add_size(child, written_bytes);
        return written_bytes;
    }

    void load(std::istream& in) {
        size_type n = 0;
        in.read(reinterpret_cast<char*>(&n), sizeof(n));
        std::vector<uint64_t> data(word_count(n), 0);
        if (!data.empty()) {
            in.read(reinterpret_cast<char*>(data.data()), data.size() * sizeof(uint64_t));
        }
        assign(data.data(), n);
    }
};

} // namespace dyn_cds

#endif // CGD_CLTJ_DETAIL_DYNAMIC_BIT_VECTOR_HPP
