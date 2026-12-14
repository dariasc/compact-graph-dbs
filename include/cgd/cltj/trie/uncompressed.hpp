#ifndef CGD_CLTJ_TRIE_UNCOMPRESSED_HPP
#define CGD_CLTJ_TRIE_UNCOMPRESSED_HPP

#include <vector>
#include <iostream>
#include <string>
#include <sdsl/bit_vectors.hpp>

namespace cgd::cltj {

class uncompact_trie {
  public:
    typedef uint64_t size_type;
    typedef uint32_t value_type;

  private:
    sdsl::int_vector<> m_ptr;
    sdsl::int_vector<> m_seq;

    void copy(const uncompact_trie& o) {
        m_ptr = o.m_ptr;
        m_seq = o.m_seq;
    }

  public:
    const sdsl::int_vector<>& seq = m_seq;

    inline value_type access(size_type i) const {
        return static_cast<value_type>(m_seq[i]);
    }

    uncompact_trie() = default;

    uncompact_trie(const std::vector<uint32_t>& syms, const std::vector<size_type>& lengths) {
        m_ptr = sdsl::int_vector<>(syms.size() + 1);
        m_seq = sdsl::int_vector<>(syms.size() + 1);
        m_seq[0] = 0;
        uint64_t pos_ptr = 0, pos_seq = 1;
        for (const auto& sym : syms) {
            m_seq[pos_seq] = sym;
            ++pos_seq;
        }
        pos_seq = 1;
        for (const auto& len : lengths) {
            m_ptr[pos_ptr] = pos_seq;
            ++pos_ptr;
            pos_seq += len;
        }
        m_ptr[pos_ptr] = pos_seq;
        m_ptr.resize(pos_ptr + 1);

        sdsl::util::bit_compress(m_seq);
        sdsl::util::bit_compress(m_ptr);
    }

    uncompact_trie(const uncompact_trie& o) {
        copy(o);
    }

    uncompact_trie(uncompact_trie&& o) {
        *this = std::move(o);
    }

    uncompact_trie& operator=(const uncompact_trie& o) {
        if (this != &o) {
            copy(o);
        }
        return *this;
    }

    uncompact_trie& operator=(uncompact_trie&& o) {
        if (this != &o) {
            m_ptr = std::move(o.m_ptr);
            m_seq = std::move(o.m_seq);
        }
        return *this;
    }

    void swap(uncompact_trie& o) {
        std::swap(m_ptr, o.m_ptr);
        std::swap(m_seq, o.m_seq);
    }

    // Returns index of child in ptr vector
    inline size_type child(uint32_t it, uint32_t n, uint32_t gap = 1) const {
        if (gap == 0)
            return n - 1;                     // first level without root
        return m_ptr[it] + (gap - 1) + n - 1; // second level without root
    }

    // Returns child count
    inline size_type children(size_type i) const {
        return m_ptr[i + 1] - m_ptr[i];
    }

    // Returns first child in seq vector
    inline size_type first_child(size_type i) const {
        return m_ptr[i];
    }

    inline size_type nodeselect(size_type i, uint64_t gap = 1) const {
        if (gap == 0)
            return i; // first level without root
        return i + gap - 1;
    }

    template <class Callback>
    inline bool for_each_child(size_type beg, size_type cnt, Callback&& cb) const {
        for (size_type i = 0; i < cnt; ++i) {
            if constexpr (std::is_void_v<std::invoke_result_t<Callback, uint32_t>>) {
                cb(m_seq[beg + i]);
            } else {
                if (!cb(m_seq[beg + i])) return false;
            }
        }
        return true;
    }

    std::pair<uint32_t, uint64_t> binary_search_seek(uint32_t val, uint32_t i, uint32_t f) const {
        if (m_seq[f] < val)
            return std::make_pair(0, f + 1);
        uint32_t mid;
        while (i < f) {
            mid = (i + f) / 2;
            if (m_seq[mid] < val) {
                i = mid + 1;
            } else {
                f = mid;
            }
        }
        return std::make_pair(m_seq[i], i);
    }

    size_type serialize(std::ostream& out, sdsl::structure_tree_node* v = nullptr, std::string name = "") const {
        sdsl::structure_tree_node* child = sdsl::structure_tree::add_child(v, name, sdsl::util::class_name(*this));
        size_type written_bytes = 0;
        written_bytes += m_ptr.serialize(out, child, "ptr");
        written_bytes += m_seq.serialize(out, child, "seq");
        sdsl::structure_tree::add_size(child, written_bytes);
        return written_bytes;
    }

    void load(std::istream& in) {
        m_ptr.load(in);
        m_seq.load(in);
    }
};

} // namespace cltj

#endif // CGD_CLTJ_TRIE_UNCOMPRESSED_HPP
