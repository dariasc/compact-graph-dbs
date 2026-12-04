/*
 * hybrid_bwt.hpp
 *
 * Hybrid Multiary BWT using hybrid_wm as drop-in storage
 * for The Ring compact graph database.
 */

#ifndef CGD_RING_STORAGE_HYBRID_BWT_HPP
#define CGD_RING_STORAGE_HYBRID_BWT_HPP

#include <cgd/ring/storage/hybrid_wm.hpp>

#include <sdsl/bit_vectors.hpp>
#include <sdsl/vectors.hpp>

#include <cstdint>
#include <iostream>
#include <string>
#include <utility>
#include <vector>

namespace cgd::ring {

template <size_t B_SIZE = 2048,
          template <size_t, size_t> class ByteRank = detail::BidirectionalByteRank>
class hybrid_bwt {
  public:
    typedef uint64_t value_type;
    typedef uint64_t size_type;
    typedef sdsl::bit_vector c_type;
    typedef sdsl::rank_support_v<> c_rank_type;
    typedef sdsl::select_support_mcl<1> c_select_1_type;
    typedef sdsl::select_support_mcl<0> c_select_0_type;
    typedef hybrid_wm<B_SIZE, ByteRank> wm_type;
    static constexpr bool is_multiary = true;

    static constexpr bool uses_scan_select() {
        return true;
    }

  private:
    wm_type m_L;
    c_type m_C;
    c_rank_type m_C_rank;
    c_select_1_type m_C_select1;
    c_select_0_type m_C_select0;

    void copy(const hybrid_bwt& o) {
        m_L = o.m_L;
        m_C = o.m_C;
        m_C_rank = o.m_C_rank;
        m_C_rank.set_vector(&m_C);
        m_C_select1 = o.m_C_select1;
        m_C_select1.set_vector(&m_C);
        m_C_select0 = o.m_C_select0;
        m_C_select0.set_vector(&m_C);
    }

  public:
    hybrid_bwt() = default;

    hybrid_bwt(const sdsl::int_vector<>& L, const std::vector<uint64_t>& C) {
        m_L.build(L);
        m_C = c_type(C[C.size() - 1] + 1 + C.size(), 0);
        for (uint64_t i = 0; i < C.size(); i++) {
            m_C[C[i] + i] = 1;
        }
        sdsl::util::init_support(m_C_rank, &m_C);
        sdsl::util::init_support(m_C_select1, &m_C);
        sdsl::util::init_support(m_C_select0, &m_C);
    }

    hybrid_bwt(const hybrid_bwt& o) {
        copy(o);
    }

    hybrid_bwt(hybrid_bwt&& o) {
        *this = std::move(o);
    }

    hybrid_bwt& operator=(const hybrid_bwt& o) {
        if (this != &o) {
            copy(o);
        }
        return *this;
    }

    hybrid_bwt& operator=(hybrid_bwt&& o) {
        if (this != &o) {
            m_L = std::move(o.m_L);
            m_C = std::move(o.m_C);
            m_C_rank = std::move(o.m_C_rank);
            m_C_rank.set_vector(&m_C);
            m_C_select1 = std::move(o.m_C_select1);
            m_C_select1.set_vector(&m_C);
            m_C_select0 = std::move(o.m_C_select0);
            m_C_select0.set_vector(&m_C);
        }
        return *this;
    }

    void swap(hybrid_bwt& o) {
        std::swap(m_L, o.m_L);
        std::swap(m_C, o.m_C);
        sdsl::util::swap_support(m_C_rank, o.m_C_rank, &m_C, &o.m_C);
        sdsl::util::swap_support(m_C_select1, o.m_C_select1, &m_C, &o.m_C);
        sdsl::util::swap_support(m_C_select0, o.m_C_select0, &m_C, &o.m_C);
    }

    void print_size() {
        size_type size_C = sdsl::size_in_bytes(m_C) + sdsl::size_in_bytes(m_C_rank) + sdsl::size_in_bytes(m_C_select1) +
                           sdsl::size_in_bytes(m_C_select0);

        std::cout << "A (hybrid WM levels) : " << m_L.total_levels << std::endl;
        std::cout << "C (bytes) : " << size_C << std::endl;
    }

    size_type serialize(std::ostream& out, sdsl::structure_tree_node* v = nullptr, std::string name = "") const {
        sdsl::structure_tree_node* child = sdsl::structure_tree::add_child(v, name, sdsl::util::class_name(*this));
        size_type written_bytes = 0;
        written_bytes += m_L.serialize(out, child, "L");
        written_bytes += m_C.serialize(out, child, "C");
        written_bytes += m_C_rank.serialize(out, child, "C_rank");
        written_bytes += m_C_select1.serialize(out, child, "C_select1");
        written_bytes += m_C_select0.serialize(out, child, "C_select0");
        sdsl::structure_tree::add_size(child, written_bytes);
        return written_bytes;
    }

    void load(std::istream& in) {
        m_L.load(in);
        m_C.load(in);
        m_C_rank.load(in, &m_C);
        m_C_select1.load(in, &m_C);
        m_C_select0.load(in, &m_C);
    }

    inline size_type get_C(const uint64_t v) const {
        return m_C_select1(v + 1) - v;
    }

    inline uint64_t LF(uint64_t i) {
        uint64_t s = m_L[i];
        return get_C(s) + m_L.rank(i, s) - 1;
    }

    uint64_t nElems(uint64_t val) {
        return get_C(val + 1) - get_C(val);
    }

    std::pair<uint64_t, uint64_t> backward_step(uint64_t left_end, uint64_t right_end, uint64_t value) const {
        return m_L.backward_step(left_end, right_end, value);
    }

    template <class Cache>
    std::pair<uint64_t, uint64_t> backward_step(uint64_t left_end, uint64_t right_end, uint64_t value,
                                                const Cache& cache) const {
        return m_L.backward_step(left_end, right_end, value, cache);
    }

    inline uint64_t bsearch_C(uint64_t value) {
        return m_C_rank(m_C_select0(value + 1));
    }

    inline uint64_t ranky(uint64_t pos, uint64_t val) const {
        return m_L.rank(pos, val);
    }

    inline uint64_t rank(uint64_t pos, uint64_t val) {
        return m_L.rank(get_C(pos), val);
    }

    inline uint64_t select(uint64_t _rank, uint64_t val) {
        return m_L.select(_rank, val);
    }

    inline std::pair<uint64_t, uint64_t> select_next(uint64_t pos, uint64_t val, uint64_t n_elems) {
        return m_L.select_next(get_C(pos), val, n_elems);
    }

    inline uint64_t min_in_range(uint64_t l, uint64_t r) {
        return m_L.range_minimum_query(l, r);
    }

    template <class Cache>
    inline uint64_t min_in_range(uint64_t l, uint64_t r, Cache& cache) {
        return m_L.range_minimum_query(l, r, cache);
    }

    inline uint64_t range_next_value(uint64_t x, uint64_t l, uint64_t r) {
        return m_L.range_next_value(x, l, r);
    }

    template <class Cache>
    inline uint64_t range_next_value(uint64_t x, uint64_t l, uint64_t r, Cache& cache) {
        return m_L.range_next_value(x, l, r, cache);
    }

    template <class Callback>
    bool for_each_value_in_range(uint64_t pos_min, uint64_t pos_max, Callback&& cb) const {
        return m_L.for_each_value_in_range(pos_min, pos_max, std::forward<Callback>(cb));
    }

    std::vector<uint64_t> values_in_range(uint64_t pos_min, uint64_t pos_max) {
        return m_L.all_values_in_range(pos_min, pos_max);
    }

    std::pair<uint64_t, uint64_t> backward_search_1_interval(uint64_t P) const {
        return {get_C(P), get_C(P + 1) - 1};
    }

    std::pair<uint64_t, uint64_t> backward_search_1_rank(uint64_t P, uint64_t S) const {
        uint64_t l = get_C(P);
        uint64_t r_excl = get_C(P + 1);
        if (l >= r_excl) return {0, 0};
        auto [rl, rr] = m_L.backward_step(l, r_excl - 1, S);
        if (rl > rr) return {0, 0};
        return {rl, rr + 1};
    }

    uint64_t backward_search_1_count(uint64_t P, uint64_t S) const {
        uint64_t l = get_C(P);
        uint64_t r_excl = get_C(P + 1);
        if (l >= r_excl) return 0;
        return m_L.range_count(l, r_excl - 1, S);
    }

    std::pair<uint64_t, uint64_t> backward_search_2_interval(uint64_t P, std::pair<uint64_t, uint64_t>& I) const {
        return {get_C(P) + I.first, get_C(P) + I.second - 1};
    }

    std::pair<uint64_t, uint64_t> backward_search_2_rank(uint64_t P, uint64_t S,
                                                         std::pair<uint64_t, uint64_t>& I) const {
        if (I.first >= I.second) return {0, 0};
        uint64_t c = get_C(P);
        auto [rl, rr] = m_L.backward_step(c + I.first, c + I.second - 1, S);
        if (rl > rr) return {0, 0};
        return {rl, rr + 1};
    }

    inline std::pair<uint64_t, uint64_t> inverse_select(uint64_t pos) {
        return m_L.inverse_select(pos);
    }

    inline uint64_t operator[](uint64_t i) {
        return m_L[i];
    }

    inline const wm_type& get_wm() const {
        return m_L;
    }
};

} // namespace cgd::ring

#endif // CGD_RING_STORAGE_HYBRID_BWT_HPP
