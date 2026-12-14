/*
 * bwt.hpp
 * Copyright (C) 2020 Adrián Gómez Brandón
 * Copyright (C) 2020 Adrián Soto
 *
 *
 * This is free software: you can redistribute it and/or modify it
 * under the terms of the GNU General Public License as published by the
 * Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This software is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along
 * with this program.  If not, see <http://www.gnu.org/licenses/>.
 */

#ifndef CGD_RING_STORAGE_BWT_HPP
#define CGD_RING_STORAGE_BWT_HPP

#include <sdsl/bit_vectors.hpp>
#include <sdsl/suffix_arrays.hpp>
#include <sdsl/vectors.hpp>
#include <sdsl/wavelet_trees.hpp>
#include <sdsl/wt_algorithm.hpp>

#include <cstdint>
#include <iostream>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace cgd::ring {

template <class bwt_bit_vector_t = sdsl::bit_vector, class bwt_rank_1_t = typename sdsl::bit_vector::rank_1_type,
          class bwt_select_1_t = sdsl::select_support_scan<1>, class bwt_select_0_t = sdsl::select_support_scan<0>>
class bwt {
  public:
    typedef uint64_t value_type;
    typedef uint64_t size_type;
    typedef sdsl::bit_vector c_type;
    typedef sdsl::rank_support_v<> c_rank_type;
    typedef sdsl::select_support_mcl<1> c_select_1_type;
    typedef sdsl::select_support_mcl<0> c_select_0_type;
    typedef sdsl::wm_int<bwt_bit_vector_t, bwt_rank_1_t, bwt_select_1_t, bwt_select_0_t> wm_type;

    static constexpr bool uses_scan_select() {
        return std::is_same<bwt_select_1_t, sdsl::select_support_scan<1>>::value ||
               std::is_same<bwt_select_0_t, sdsl::select_support_scan<0>>::value;
    }

  private:
    wm_type m_L;
    c_type m_C;
    c_rank_type m_C_rank;
    c_select_1_type m_C_select1;
    c_select_0_type m_C_select0;

    void copy(const bwt& o) {
        m_L = o.m_L;
        m_C = o.m_C;
        m_C_rank = o.m_C_rank;
        m_C_rank.set_vector(&m_C);
        m_C_select1 = o.m_C_select1;
        m_C_select1.set_vector(&m_C);
        m_C_select0 = o.m_C_select0;
        m_C_select0.set_vector(&m_C);
    }

    template <class Callback>
    bool for_each_value_in_range_helper(typename wm_type::node_type v, sdsl::range_type r, Callback& cb) const {
        if (std::get<0>(r) > std::get<1>(r)) {
            return true;
        }
        if (v.level == m_L.max_level) {
            return cb(v.sym);
        }
        auto c_v = m_L.expand(v);
        auto c_r = m_L.expand(v, r);
        if (!sdsl::empty(std::get<0>(c_r))) {
            if (!for_each_value_in_range_helper(std::get<0>(c_v), std::get<0>(c_r), cb)) {
                return false;
            }
        }
        if (!sdsl::empty(std::get<1>(c_r))) {
            if (!for_each_value_in_range_helper(std::get<1>(c_v), std::get<1>(c_r), cb)) {
                return false;
            }
        }
        return true;
    }

  public:
    bwt() = default;

    bwt(const sdsl::int_vector<>& L, const std::vector<uint64_t>& C) {
        // Build the wavelet matrix.
        sdsl::construct_im(m_L, L);
        // Build C and its rank/select supports.
        m_C = c_type(C[C.size() - 1] + 1 + C.size(), 0);
        for (uint64_t i = 0; i < C.size(); i++) {
            m_C[C[i] + i] = 1;
        }
        sdsl::util::init_support(m_C_rank, &m_C);
        sdsl::util::init_support(m_C_select1, &m_C);
        sdsl::util::init_support(m_C_select0, &m_C);
    }

    bwt(const bwt& o) {
        copy(o);
    }

    bwt(bwt&& o) {
        *this = std::move(o);
    }

    bwt& operator=(const bwt& o) {
        if (this != &o) {
            copy(o);
        }
        return *this;
    }

    bwt& operator=(bwt&& o) {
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

    void swap(bwt& o) {
        std::swap(m_L, o.m_L);
        std::swap(m_C, o.m_C);
        sdsl::util::swap_support(m_C_rank, o.m_C_rank, &m_C, &o.m_C);
        sdsl::util::swap_support(m_C_select1, o.m_C_select1, &m_C, &o.m_C);
        sdsl::util::swap_support(m_C_select0, o.m_C_select0, &m_C, &o.m_C);
    }

    void print_size() {
        size_type size_A = sdsl::size_in_bytes(m_L);
        size_type size_C = sdsl::size_in_bytes(m_C) + sdsl::size_in_bytes(m_C_rank) + sdsl::size_in_bytes(m_C_select1) +
                           sdsl::size_in_bytes(m_C_select0);

        std::cout << "A (bytes) : " << size_A << std::endl;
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
        return {m_L.rank(left_end, value), m_L.rank(right_end + 1, value) - 1};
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

    inline uint64_t range_next_value(uint64_t x, uint64_t l, uint64_t r) {
        return m_L.range_next_value(x, l, r);
    }

    inline bool range_contains(uint64_t x, uint64_t l, uint64_t r) const {
        if (l > r || l >= m_L.size()) {
            return false;
        }
        if (r >= m_L.size()) {
            r = m_L.size() - 1;
        }
        if (m_L.max_level < 64 && x >= (1ULL << m_L.max_level)) {
            return false;
        }
        auto v = m_L.root();
        sdsl::range_type rng{l, r};
        for (uint32_t level = 0; level < m_L.max_level; ++level) {
            const uint64_t bit = (x >> (m_L.max_level - 1 - level)) & 1ULL;
            auto c_r = m_L.expand(v, rng);
            rng = bit ? std::get<1>(c_r) : std::get<0>(c_r);
            if (sdsl::empty(rng)) {
                return false;
            }
            if (level + 1 < m_L.max_level) {
                auto c_v = m_L.expand(v);
                v = bit ? std::get<1>(c_v) : std::get<0>(c_v);
            }
        }
        return true;
    }

    template <class Callback>
    bool for_each_value_in_range(uint64_t pos_min, uint64_t pos_max, Callback&& cb) const {
        if (pos_min > pos_max || pos_min >= m_L.size()) {
            return true;
        }
        if (pos_max >= m_L.size()) {
            pos_max = m_L.size() - 1;
        }
        return for_each_value_in_range_helper(m_L.root(), {pos_min, pos_max}, cb);
    }

    std::vector<uint64_t> values_in_range(uint64_t pos_min, uint64_t pos_max) {
        return m_L.all_values_in_range(pos_min, pos_max);
    }

    // Backward search for a pattern of length one.
    std::pair<uint64_t, uint64_t> backward_search_1_interval(uint64_t P) const {
        return {get_C(P), get_C(P + 1) - 1};
    }

    // Backward search for a pattern of length one, returning ranks.
    std::pair<uint64_t, uint64_t> backward_search_1_rank(uint64_t P, uint64_t S) const {
        return {m_L.rank(get_C(P), S), m_L.rank(get_C(P + 1), S)};
    }

    uint64_t backward_search_1_count(uint64_t P, uint64_t S) const {
        return m_L.rank(get_C(P + 1), S) - m_L.rank(get_C(P), S);
    }

    // Backward search for a pattern of length two. The result is empty when the pattern is absent.
    std::pair<uint64_t, uint64_t> backward_search_2_interval(uint64_t P, std::pair<uint64_t, uint64_t>& I) const {
        return {get_C(P) + I.first, get_C(P) + I.second - 1};
    }

    std::pair<uint64_t, uint64_t> backward_search_2_rank(uint64_t P, uint64_t S,
                                                         std::pair<uint64_t, uint64_t>& I) const {
        uint64_t c = get_C(P);
        return {m_L.rank(c + I.first, S), m_L.rank(c + I.second, S)};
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

typedef bwt<> bwt_no_select;
typedef bwt<sdsl::bit_vector, typename sdsl::bit_vector::rank_1_type, typename sdsl::bit_vector::select_1_type,
            typename sdsl::bit_vector::select_0_type>
    bwt_plain;

typedef bwt<sdsl::rrr_vector<15>, typename sdsl::rrr_vector<15>::rank_1_type,
            typename sdsl::rrr_vector<15>::select_1_type, typename sdsl::rrr_vector<15>::select_0_type>
    bwt_rrr;

} // namespace ring

#endif // CGD_RING_STORAGE_BWT_HPP
