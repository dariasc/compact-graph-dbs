#ifndef CGD_CLTJ_TRIE_COMPACT_HPP
#define CGD_CLTJ_TRIE_COMPACT_HPP

#include <vector>
#include <iostream>
#include <string>
#include <sdsl/vectors.hpp>
#include <sdsl/select_support_mcl.hpp>
#include <cgd/cltj/detail/successor.hpp>
#include <cgd/cltj/detail/compact_unpack.hpp>

namespace cgd::cltj {

class compact_trie {
  public:
    typedef uint64_t size_type;
    typedef uint32_t value_type;

  private:
    sdsl::bit_vector m_bv;
    sdsl::int_vector<> m_seq2; // labels of the level-2 edges
    sdsl::int_vector<> m_seq3; // labels of the level-3 edges (empty in partial tries)
    size_type m_n2 = 0;        // number of level-2 edges
    cgd::cltj::detail::succ_support_v<0> m_succ0;
    sdsl::select_support_mcl<0> m_select0;

    void copy(const compact_trie& o) {
        m_bv = o.m_bv;
        m_seq2 = o.m_seq2;
        m_seq3 = o.m_seq3;
        m_n2 = o.m_n2;
        m_succ0 = o.m_succ0;
        m_succ0.set_vector(&m_bv);
        m_select0 = o.m_select0;
        m_select0.set_vector(&m_bv);
    }

    static std::pair<uint32_t, uint64_t> gallop_seek(const sdsl::int_vector<>& seq, uint64_t off, uint32_t val,
                                                     uint64_t i, uint64_t f) {
        if (i > f) {
            return std::make_pair(0, f + 1);
        }
        const uint8_t* byte_ptr = reinterpret_cast<const uint8_t*>(seq.data());
        const uint8_t width = seq.width();
        const uint64_t mask = (1ULL << width) - 1ULL;

        uint32_t first_elem = detail::get_int_unaligned(byte_ptr, width, mask, i - off);
        if (first_elem >= val) {
            return std::make_pair(first_elem, i);
        }

        // Gallop from i: seq[i - off] < val
        uint64_t lo = i;
        uint64_t step = 1;
        uint64_t hi = i;
        while (true) {
            uint64_t rem = f - lo;
            if (step >= rem) {
                hi = f;
                break;
            }
            hi = lo + step;
            if (detail::get_int_unaligned(byte_ptr, width, mask, hi - off) >= val) {
                break;
            }
            lo = hi;
            step <<= 1;
        }

        if (detail::get_int_unaligned(byte_ptr, width, mask, hi - off) < val) {
            return std::make_pair(0, f + 1);
        }

        // seq[lo - off] < val <= seq[hi - off], so answer is in [lo + 1, hi]
        ++lo;
        while (lo < hi) {
            uint64_t mid = lo + (hi - lo) / 2;
            uint32_t mid_elem = detail::get_int_unaligned(byte_ptr, width, mask, mid - off);
            if (mid_elem < val) {
                lo = mid + 1;
            } else {
                hi = mid;
            }
        }
        return std::make_pair(detail::get_int_unaligned(byte_ptr, width, mask, lo - off), lo);
    }

  public:
    const sdsl::bit_vector& bv = m_bv;

    compact_trie() = default;

    compact_trie(const std::vector<uint32_t>& syms, const std::vector<size_type>& lengths, size_type n1) {
        m_bv = sdsl::bit_vector(syms.size() + 1, 1);
        m_bv[0] = 0;
        uint64_t pos_bv = 0;
        m_n2 = 0;
        for (size_type k = 0; k < lengths.size(); ++k) {
            pos_bv = pos_bv + lengths[k];
            m_bv[pos_bv] = 0;
            if (k < n1) {
                m_n2 += lengths[k];
            }
        }
        m_seq2 = sdsl::int_vector<>(m_n2);
        m_seq3 = sdsl::int_vector<>(syms.size() - m_n2);
        for (size_type j = 0; j < m_n2; ++j) {
            m_seq2[j] = syms[j];
        }
        for (size_type j = m_n2; j < syms.size(); ++j) {
            m_seq3[j - m_n2] = syms[j];
        }

        sdsl::util::bit_compress(m_seq2);
        sdsl::util::bit_compress(m_seq3);
        sdsl::util::init_support(m_succ0, &m_bv);
        sdsl::util::init_support(m_select0, &m_bv);
    }

    compact_trie(const std::vector<uint32_t>& syms, const std::vector<size_type>& lengths)
        : compact_trie(syms, lengths, lengths.size()) {}

    compact_trie(const compact_trie& o) {
        copy(o);
    }

    compact_trie(compact_trie&& o) {
        *this = std::move(o);
    }

    compact_trie& operator=(const compact_trie& o) {
        if (this != &o) {
            copy(o);
        }
        return *this;
    }

    compact_trie& operator=(compact_trie&& o) {
        if (this != &o) {
            m_bv = std::move(o.m_bv);
            m_seq2 = std::move(o.m_seq2);
            m_seq3 = std::move(o.m_seq3);
            m_n2 = o.m_n2;
            m_succ0 = std::move(o.m_succ0);
            m_succ0.set_vector(&m_bv);
            m_select0 = std::move(o.m_select0);
            m_select0.set_vector(&m_bv);
        }
        return *this;
    }

    void swap(compact_trie& o) {
        std::swap(m_bv, o.m_bv);
        std::swap(m_seq2, o.m_seq2);
        std::swap(m_seq3, o.m_seq3);
        std::swap(m_n2, o.m_n2);
        sdsl::util::swap_support(m_succ0, o.m_succ0, &m_bv, &o.m_bv);
        sdsl::util::swap_support(m_select0, o.m_select0, &m_bv, &o.m_bv);
    }

    // Returns index of the nth child of current node
    inline size_type child(uint32_t it, uint32_t n, uint32_t gap = 1) const {
        return m_select0(it + gap + n);
    }

    inline size_type nodeselect(uint32_t it, uint32_t gap = 1) const {
        return child(it, 1, gap);
    }

    // Returns child count of given node
    size_type children(size_type i) const {
        return m_succ0(i + 1) - i;
    }

    size_type first_child(size_type i) const {
        return i;
    }

    inline value_type access(size_type i) const {
        return (i < m_n2) ? static_cast<value_type>(m_seq2[i]) : static_cast<value_type>(m_seq3[i - m_n2]);
    }

    template <class Callback>
    inline bool for_each_child(size_type beg, size_type cnt, Callback&& cb) const {
        if (beg < m_n2) {
            return detail::for_each_child(m_seq2, beg, cnt, std::forward<Callback>(cb));
        }
        return detail::for_each_child(m_seq3, beg - m_n2, cnt, std::forward<Callback>(cb));
    }

    std::pair<uint32_t, uint64_t> binary_search_seek(uint32_t val, uint64_t i, uint64_t f) const {
        if (f < m_n2) {
            return gallop_seek(m_seq2, 0, val, i, f);
        }
        return gallop_seek(m_seq3, m_n2, val, i, f);
    }

    void print() const {
        for (auto i = 0; i < m_bv.size(); ++i) {
            std::cout << (uint)m_bv[i];
        }
        std::cout << std::endl;
    }

    size_type serialize(std::ostream& out, sdsl::structure_tree_node* v = nullptr, std::string name = "") const {
        sdsl::structure_tree_node* child = sdsl::structure_tree::add_child(v, name, sdsl::util::class_name(*this));
        size_type written_bytes = 0;
        written_bytes += m_bv.serialize(out, child, "bv");
        written_bytes += m_seq2.serialize(out, child, "seq2");
        written_bytes += m_seq3.serialize(out, child, "seq3");
        written_bytes += sdsl::write_member(m_n2, out, child, "n2");
        written_bytes += m_succ0.serialize(out, child, "succ0");
        written_bytes += m_select0.serialize(out, child, "select0");
        sdsl::structure_tree::add_size(child, written_bytes);
        return written_bytes;
    }

    void load(std::istream& in) {
        m_bv.load(in);
        m_seq2.load(in);
        m_seq3.load(in);
        sdsl::read_member(m_n2, in);
        m_succ0.load(in, &m_bv);
        m_select0.load(in, &m_bv);
    }
};

} // namespace cltj

#endif // CGD_CLTJ_TRIE_COMPACT_HPP
