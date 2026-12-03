#ifndef CGD_CLTJ_TRIE_COMPACT_STATS_HPP
#define CGD_CLTJ_TRIE_COMPACT_STATS_HPP

#include <vector>
#include <iostream>
#include <string>
#include <sdsl/vectors.hpp>
#include <sdsl/select_support_mcl.hpp>
#include <cgd/cltj/detail/successor.hpp>
#include <cgd/cltj/detail/compact_unpack.hpp>

namespace cgd::cltj {

class compact_trie_stats {
  public:
    typedef uint64_t size_type;
    typedef uint32_t value_type;

  private:
    sdsl::bit_vector m_bv;
    sdsl::int_vector<> m_seq;
    cgd::cltj::detail::succ_support_v<0> m_succ0;
    sdsl::select_support_mcl<0> m_select0;
    size_type m_count_select = 0;

    void copy(const compact_trie_stats& o) {
        m_bv = o.m_bv;
        m_seq = o.m_seq;
        m_succ0 = o.m_succ0;
        m_succ0.set_vector(&m_bv);
        m_select0 = o.m_select0;
        m_select0.set_vector(&m_bv);
        m_count_select = o.m_count_select;
    }

  public:
    const sdsl::int_vector<>& seq = m_seq;
    const size_type& count_select = m_count_select;

    compact_trie_stats() = default;

    compact_trie_stats(const std::vector<uint32_t>& syms, const std::vector<size_type>& lengths) {
        m_bv = sdsl::bit_vector(syms.size() + 1, 1);
        m_seq = sdsl::int_vector<>(syms.size());
        m_bv[0] = 0;
        uint64_t pos_bv = 0, pos_seq = 0;
        for (const auto& sym : syms) {
            m_seq[pos_seq] = sym;
            ++pos_seq;
        }
        for (const auto& len : lengths) {
            pos_bv = pos_bv + len;
            m_bv[pos_bv] = 0;
        }

        sdsl::util::bit_compress(m_seq);
        sdsl::util::init_support(m_succ0, &m_bv);
        sdsl::util::init_support(m_select0, &m_bv);
    }

    compact_trie_stats(const compact_trie_stats& o) {
        copy(o);
    }

    compact_trie_stats(compact_trie_stats&& o) {
        *this = std::move(o);
    }

    compact_trie_stats& operator=(const compact_trie_stats& o) {
        if (this != &o) {
            copy(o);
        }
        return *this;
    }

    compact_trie_stats& operator=(compact_trie_stats&& o) {
        if (this != &o) {
            m_bv = std::move(o.m_bv);
            m_seq = std::move(o.m_seq);
            m_succ0 = std::move(o.m_succ0);
            m_succ0.set_vector(&m_bv);
            m_select0 = std::move(o.m_select0);
            m_select0.set_vector(&m_bv);
            m_count_select = o.m_count_select;
        }
        return *this;
    }

    void swap(compact_trie_stats& o) {
        std::swap(m_bv, o.m_bv);
        std::swap(m_seq, o.m_seq);
        sdsl::util::swap_support(m_succ0, o.m_succ0, &m_bv, &o.m_bv);
        sdsl::util::swap_support(m_select0, o.m_select0, &m_bv, &o.m_bv);
        std::swap(m_count_select, o.m_count_select);
    }

    // Returns index of the nth child of current node
    inline size_type child(uint32_t it, uint32_t n, uint32_t gap = 1) {
        ++m_count_select;
        return m_select0(it + gap + n);
    }

    inline size_type nodeselect(uint32_t it, uint32_t gap = 1) {
        return child(it, 1, gap);
    }

    // Returns child count of given node
    size_type children(size_type i) {
        ++m_count_select;
        return m_succ0(i + 1) - i;
    }

    size_type first_child(size_type i) const {
        return i;
    }

    template <class Callback>
    inline bool for_each_child(size_type beg, size_type cnt, Callback&& cb) const {
        return detail::for_each_child(m_seq, beg, cnt, std::forward<Callback>(cb));
    }

    std::pair<uint32_t, uint64_t> binary_search_seek(uint32_t val, uint32_t i, uint32_t f) const {
        if (i > f) {
            return std::make_pair(0, f + 1);
        }
        const uint8_t* byte_ptr = reinterpret_cast<const uint8_t*>(m_seq.data());
        const uint8_t width = m_seq.width();
        const uint64_t mask = (1ULL << width) - 1ULL;

        uint32_t first_elem = detail::get_int_unaligned(byte_ptr, width, mask, i);
        if (first_elem >= val) {
            return std::make_pair(first_elem, i);
        }

        // Gallop from i: seq[i] < val
        uint32_t lo = i;
        uint64_t step = 1;
        uint32_t hi = i;
        while (true) {
            uint64_t rem = f - lo;
            if (step >= rem) {
                hi = f;
                break;
            }
            hi = lo + static_cast<uint32_t>(step);
            if (detail::get_int_unaligned(byte_ptr, width, mask, hi) >= val) {
                break;
            }
            lo = hi;
            step <<= 1;
        }

        if (detail::get_int_unaligned(byte_ptr, width, mask, hi) < val) {
            return std::make_pair(0, f + 1);
        }

        // seq[lo] < val <= seq[hi], so answer is in [lo + 1, hi]
        ++lo;
        while (lo < hi) {
            uint32_t mid = lo + (hi - lo) / 2;
            uint32_t mid_elem = detail::get_int_unaligned(byte_ptr, width, mask, mid);
            if (mid_elem < val) {
                lo = mid + 1;
            } else {
                hi = mid;
            }
        }
        return std::make_pair(detail::get_int_unaligned(byte_ptr, width, mask, lo), lo);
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
        written_bytes += m_seq.serialize(out, child, "seq");
        written_bytes += m_succ0.serialize(out, child, "succ0");
        written_bytes += m_select0.serialize(out, child, "select0");
        sdsl::structure_tree::add_size(child, written_bytes);
        return written_bytes;
    }

    void load(std::istream& in) {
        m_bv.load(in);
        m_seq.load(in);
        m_succ0.load(in, &m_bv);
        m_select0.load(in, &m_bv);
    }
};

} // namespace cltj

#endif // CGD_CLTJ_TRIE_COMPACT_STATS_HPP
