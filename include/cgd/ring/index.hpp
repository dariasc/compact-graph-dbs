/*
 * ring.hpp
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

#ifndef CGD_RING_INDEX_HPP
#define CGD_RING_INDEX_HPP

#include <algorithm>
#include <cassert>
#include <cstdint>
#include <iosfwd>
#include <queue>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include <cgd/ring/storage/bwt.hpp>
#include <cgd/ring/storage/byte_bwt.hpp>
#include <cgd/ring/storage/interval.hpp>
#include <cgd/ring/query/approx_intersect.hpp>
#include <cgd/rdf/types.hpp>

namespace cgd::ring {

template <class bwt_so_t = bwt<>, class bwt_p_t = bwt_plain> class index {
  public:
    typedef uint64_t size_type;
    typedef uint64_t value_type;
    typedef bwt_so_t bwt_type;
    typedef bwt_p_t bwt_p_type;
    typedef cgd::rdf::triple spo_triple_type;

  private:
    bwt_type m_bwt_s;
    bwt_p_type m_bwt_p;
    bwt_type m_bwt_o;

    size_type m_max_s = 0;
    size_type m_max_p = 0;
    size_type m_max_o = 0;
    size_type m_n_triples = 0;

    template <class source_bwt_t, class previous_bwt_t, class target_bwt_t>
    value_type min_forward(bwt_interval& interval, value_type source_value, source_bwt_t& source,
                           previous_bwt_t& previous, target_bwt_t& target) {
        if (source_bwt_t::uses_scan_select()) {
            const auto rank_value = previous.inverse_select(interval.left());
            const auto value = target[target.get_C(rank_value.second) + rank_value.first];
            interval.set_stored_values(value, 0);
            return value;
        }

        const auto selected = source.select_next(1, source_value, previous.nElems(source_value));
        const auto value = source.bsearch_C(selected.first) - 1;
        interval.set_stored_values(value, selected.second);
        return value;
    }

    template <class source_bwt_t, class previous_bwt_t, class target_bwt_t>
    value_type next_forward(bwt_interval& interval, value_type source_value, value_type target_value,
                            value_type max_target_value, source_bwt_t& source, previous_bwt_t& previous,
                            target_bwt_t& target) {
        if (target_value > max_target_value)
            return 0;

        if (source_bwt_t::uses_scan_select()) {
            const auto offset = source.rank(target_value, source_value);
            if (offset >= interval.size())
                return 0;

            const auto rank_value = previous.inverse_select(interval.left() + offset);
            const auto value = target[target.get_C(rank_value.second) + rank_value.first];
            interval.set_stored_values(value, offset);
            return value;
        }

        const auto selected = source.select_next(target_value, source_value, previous.nElems(source_value));
        if (selected.first == 0 && selected.second == 0)
            return 0;

        const auto value = source.bsearch_C(selected.first) - 1;
        interval.set_stored_values(value, selected.second);
        return value;
    }

  public:
    index() = default;

    index(std::vector<spo_triple_type>& D) {
        if (D.empty())
            return;
        uint64_t i;
        std::vector<spo_triple_type>::iterator it, triple_begin = D.begin(), triple_end = D.end();
        uint64_t U, n = m_n_triples = D.size();

        {
            m_max_p = std::get<1>(D[0]), U = std::get<0>(D[0]);
            if (std::get<2>(D[0]) > U)
                U = std::get<2>(D[0]);

            for (i = 1; i < n; i++) {
                if (std::get<1>(D[i]) > m_max_p)
                    m_max_p = std::get<1>(D[i]);

                if (std::get<0>(D[i]) > U)
                    U = std::get<0>(D[i]);

                if (std::get<2>(D[i]) > U)
                    U = std::get<2>(D[i]);
            }
        }
        uint64_t alphabet_SO = U;
        m_max_s = m_max_o = alphabet_SO;

        std::vector<uint32_t> M_O, M_S, M_P;

        M_S.resize(alphabet_SO + 1, 0);
        M_S.shrink_to_fit();

        for (it = triple_begin, i = 0; i < n; i++, it++)
            M_S[std::get<0>(*it)]++;

        // Sort the triples lexicographically.
        std::sort(triple_begin, triple_end);

        {
            uint64_t i, c;
            std::vector<uint64_t> new_C_O;
            uint64_t cur_pos = 1;
            new_C_O.push_back(0); // Sentinel.
            new_C_O.push_back(cur_pos);
            for (c = 2; c <= alphabet_SO; c++) {
                cur_pos += M_S[c - 1];
                new_C_O.push_back(cur_pos);
            }
            new_C_O.push_back(n + 1);
            new_C_O.shrink_to_fit();

            M_S.clear();
            M_S.shrink_to_fit();

            sdsl::int_vector<> new_O(n + 1);
            new_O[0] = 0;
            for (i = 1; i <= n; i++)
                new_O[i] = std::get<2>(D[i - 1]);

            sdsl::util::bit_compress(new_O);
            m_bwt_o = bwt_type(new_O, new_C_O);
        }

        M_O.resize(alphabet_SO + 1, 0);
        M_O.shrink_to_fit();

        for (it = triple_begin, i = 0; i < n; i++, it++)
            M_O[std::get<2>(*it)]++;

        std::stable_sort(D.begin(), D.end(), [](const spo_triple_type& a, const spo_triple_type& b) {
            return std::get<2>(a) < std::get<2>(b);
        });
        {
            uint64_t c, i;
            std::vector<uint64_t> new_C_P;

            uint64_t cur_pos = 1;
            new_C_P.push_back(0); // Sentinel.
            new_C_P.push_back(cur_pos);
            for (c = 2; c <= alphabet_SO; c++) {
                cur_pos += M_O[c - 1];
                new_C_P.push_back(cur_pos);
            }
            new_C_P.push_back(n + 1);
            new_C_P.shrink_to_fit();

            M_O.clear();

            sdsl::int_vector<> new_P(n + 1);
            new_P[0] = 0;
            for (i = 1; i <= n; i++)
                new_P[i] = std::get<1>(D[i - 1]);

            sdsl::util::bit_compress(new_P);
            m_bwt_p = bwt_p_type(new_P, new_C_P);
        }

        M_P.resize(m_max_p + 1, 0);
        M_P.shrink_to_fit();

        for (it = triple_begin, i = 0; i < n; i++, it++)
            M_P[std::get<1>(*it)]++;

        std::stable_sort(D.begin(), D.end(), [](const spo_triple_type& a, const spo_triple_type& b) {
            return std::get<1>(a) < std::get<1>(b);
        });
        {
            uint64_t i, c;
            std::vector<uint64_t> new_C_S;

            uint64_t cur_pos = 1;
            new_C_S.push_back(0); // Sentinel.
            new_C_S.push_back(cur_pos);
            for (c = 2; c <= m_max_p; c++) {
                cur_pos += M_P[c - 1];
                new_C_S.push_back(cur_pos);
            }
            new_C_S.push_back(n + 1);
            new_C_S.shrink_to_fit();

            M_P.clear();

            sdsl::int_vector<> new_S(n + 1);
            new_S[0] = 0;
            for (i = 1; i <= n; i++)
                new_S[i] = std::get<0>(D[i - 1]);
            sdsl::util::bit_compress(new_S);

            m_bwt_s = bwt_type(new_S, new_C_S);
        }
    }

    const bwt_type& s_spo() const {
        return m_bwt_s;
    }

    const bwt_p_type& p_spo() const {
        return m_bwt_p;
    }

    const bwt_type& o_spo() const {
        return m_bwt_o;
    }

    bool empty() const {
        return m_n_triples == 0;
    }

    size_type n_triples() const {
        return m_n_triples;
    }

    size_type max_s() const {
        return m_max_s;
    }

    size_type max_p() const {
        return m_max_p;
    }

    size_type max_o() const {
        return m_max_o;
    }

    size_type serialize(std::ostream& out, sdsl::structure_tree_node* v = nullptr, std::string name = "") const {
        sdsl::structure_tree_node* child = sdsl::structure_tree::add_child(v, name, sdsl::util::class_name(*this));
        size_type written_bytes = 0;
        written_bytes += m_bwt_s.serialize(out, child, "bwt_s");
        written_bytes += m_bwt_p.serialize(out, child, "bwt_p");
        written_bytes += m_bwt_o.serialize(out, child, "bwt_o");
        written_bytes += sdsl::write_member(m_max_s, out, child, "max_s");
        written_bytes += sdsl::write_member(m_max_p, out, child, "max_p");
        written_bytes += sdsl::write_member(m_max_o, out, child, "max_o");
        written_bytes += sdsl::write_member(m_n_triples, out, child, "n_triples");
        sdsl::structure_tree::add_size(child, written_bytes);
        return written_bytes;
    }

    void load(std::istream& in) {
        m_bwt_s.load(in);
        m_bwt_p.load(in);
        m_bwt_o.load(in);
        sdsl::read_member(m_max_s, in);
        sdsl::read_member(m_max_p, in);
        sdsl::read_member(m_max_o, in);
        sdsl::read_member(m_n_triples, in);
    }

    std::pair<uint64_t, uint64_t> init_S(uint64_t S) const {
        return m_bwt_o.backward_search_1_interval(S);
    }

    std::pair<uint64_t, uint64_t> init_P(uint64_t P) const {
        return m_bwt_s.backward_search_1_interval(P);
    }

    std::pair<uint64_t, uint64_t> init_O(uint64_t O) const {
        return m_bwt_p.backward_search_1_interval(O);
    }

    // POS -> SPO
    std::pair<uint64_t, uint64_t> init_SP(uint64_t S, uint64_t P) const {
        auto I = m_bwt_s.backward_search_1_rank(P, S);
        return m_bwt_o.backward_search_2_interval(S, I);
    }

    // SPO -> OSP
    std::pair<uint64_t, uint64_t> init_SO(uint64_t S, uint64_t O) const {
        auto I = m_bwt_o.backward_search_1_rank(S, O);
        return m_bwt_p.backward_search_2_interval(O, I);
    }

    // OSP -> POS
    std::pair<uint64_t, uint64_t> init_PO(uint64_t P, uint64_t O) const {
        auto I = m_bwt_p.backward_search_1_rank(O, P);
        return m_bwt_s.backward_search_2_interval(P, I);
    }

    // OSP -> POS -> SPO
    std::pair<uint64_t, uint64_t> init_SPO(uint64_t S, uint64_t P, uint64_t O) const {
        auto I = m_bwt_p.backward_search_1_rank(O, P);
        I = m_bwt_s.backward_search_2_rank(P, S, I);
        return m_bwt_o.backward_search_2_interval(S, I);
    }

    bwt_interval open_PSO() {
        return bwt_interval(1, m_n_triples);
    }

    bwt_interval down_P_S(bwt_interval& p_int, uint64_t s) {
        auto I = p_int.backward_step(s, m_bwt_s);
        uint64_t c = m_bwt_o.get_C(s);
        return bwt_interval(I.first + c, I.second + c);
    }

    uint64_t min_O_in_S(bwt_interval& I) {
        return I.begin(m_bwt_o);
    }

    uint64_t next_O_in_S(bwt_interval& I, uint64_t O) {
        if (O > m_max_o)
            return 0;
        return I.next_value(O, m_bwt_o);
    }

    bool there_are_O_in_S(bwt_interval& I) {
        return I.get_cur_value() != I.end();
    }

    uint64_t min_O_in_PS(bwt_interval& I) {
        return I.begin(m_bwt_o);
    }

    uint64_t next_O_in_PS(bwt_interval& I, uint64_t O) {
        if (O > m_max_o)
            return 0;
        return I.next_value(O, m_bwt_o);
    }

    bool there_are_O_in_PS(bwt_interval& I) {
        return I.get_cur_value() != I.end();
    }

    std::vector<uint64_t> all_O_in_range(bwt_interval& I) {
        return m_bwt_o.values_in_range(I.left(), I.right());
    }

    template <class Callback>
    bool for_each_O_in_range(bwt_interval& I, Callback&& cb) {
        if constexpr (requires { m_bwt_o.for_each_value_in_range(I.left(), I.right(), cb); }) {
            return m_bwt_o.for_each_value_in_range(I.left(), I.right(), std::forward<Callback>(cb));
        } else {
            const auto values = m_bwt_o.values_in_range(I.left(), I.right());
            for (const auto v : values) {
                if (!cb(v)) return false;
            }
            return true;
        }
    }

    bwt_interval open_OPS() {
        return bwt_interval(1, m_n_triples);
    }

    bwt_interval down_O_P(bwt_interval& o_int, uint64_t p) {
        auto I = o_int.backward_step(p, m_bwt_p);
        uint64_t c = m_bwt_s.get_C(p);
        return bwt_interval(I.first + c, I.second + c);
    }

    uint64_t min_S_in_OP(bwt_interval& I) {
        return I.begin(m_bwt_s);
    }

    uint64_t next_S_in_OP(bwt_interval& I, uint64_t s_value) {
        if (s_value > m_max_s)
            return 0;
        return I.next_value(s_value, m_bwt_s);
    }

    bool there_are_S_in_OP(bwt_interval& I) {
        return I.get_cur_value() != I.end();
    }

    uint64_t min_S_in_P(bwt_interval& I) {
        return I.begin(m_bwt_s);
    }

    uint64_t next_S_in_P(bwt_interval& I, uint64_t s_value) {
        if (s_value > m_max_s)
            return 0;
        return I.next_value(s_value, m_bwt_s);
    }

    bool there_are_S_in_P(bwt_interval& I) {
        return I.get_cur_value() != I.end();
    }

    std::vector<uint64_t> all_S_in_range(bwt_interval& I) {
        return m_bwt_s.values_in_range(I.left(), I.right());
    }

    template <class Callback>
    bool for_each_S_in_range(bwt_interval& I, Callback&& cb) {
        if constexpr (requires { m_bwt_s.for_each_value_in_range(I.left(), I.right(), cb); }) {
            return m_bwt_s.for_each_value_in_range(I.left(), I.right(), std::forward<Callback>(cb));
        } else {
            const auto values = m_bwt_s.values_in_range(I.left(), I.right());
            for (const auto v : values) {
                if (!cb(v)) return false;
            }
            return true;
        }
    }

    bwt_interval open_SOP() {
        return bwt_interval(1, m_n_triples);
    }

    bwt_interval down_S_O(bwt_interval& s_int, uint64_t o) {
        std::pair<uint64_t, uint64_t> I = s_int.backward_step(o, m_bwt_o);
        uint64_t c = m_bwt_p.get_C(o);
        return bwt_interval(I.first + c, I.second + c);
    }

    uint64_t min_P_in_SO(bwt_interval& I) {
        return I.begin(m_bwt_p);
    }

    uint64_t next_P_in_SO(bwt_interval& I, uint64_t p_value) {
        if (p_value > m_max_p)
            return 0;
        return I.next_value(p_value, m_bwt_p);
    }

    bool there_are_P_in_SO(bwt_interval& I) {
        return I.get_cur_value() != I.end();
    }

    uint64_t min_P_in_O(bwt_interval& I) {
        return I.begin(m_bwt_p);
    }

    uint64_t next_P_in_O(bwt_interval& I, uint64_t p_value) {
        if (p_value > m_max_p)
            return 0;
        return I.next_value(p_value, m_bwt_p);
    }

    bool there_are_P_in_O(bwt_interval& I) {
        return I.get_cur_value() != I.end();
    }

    std::vector<uint64_t> all_P_in_range(bwt_interval& I) {
        return m_bwt_p.values_in_range(I.left(), I.right());
    }

    template <class Callback>
    bool for_each_P_in_range(bwt_interval& I, Callback&& cb) {
        if constexpr (requires { m_bwt_p.for_each_value_in_range(I.left(), I.right(), cb); }) {
            return m_bwt_p.for_each_value_in_range(I.left(), I.right(), std::forward<Callback>(cb));
        } else {
            const auto values = m_bwt_p.values_in_range(I.left(), I.right());
            for (const auto v : values) {
                if (!cb(v)) return false;
            }
            return true;
        }
    }

    bwt_interval open_SPO() {
        return bwt_interval(1, m_n_triples);
    }

    uint64_t min_S(bwt_interval& I) {
        return I.begin(m_bwt_s);
    }

    uint64_t next_S(bwt_interval& I, uint64_t s_value) {
        if (s_value > m_max_s)
            return 0;

        return I.next_value(s_value, m_bwt_s);
    }

    bwt_interval down_S(uint64_t s_value) {
        std::pair<uint64_t, uint64_t> i = init_S(s_value);
        return bwt_interval(i.first, i.second);
    }

    bwt_interval down_S_P(bwt_interval& s_int, uint64_t s_value, uint64_t p_value) {
        std::pair<uint64_t, uint64_t> q = s_int.get_stored_values();
        uint64_t b = q.first;
        if (q.first != p_value) {
            const auto interval = init_SP(s_value, p_value);
            return bwt_interval(interval.first, interval.second);
        }
        uint64_t start = q.second;
        if (start + 1 == s_int.size()) {
            return bwt_interval(s_int.right(), s_int.right());
        }
        uint64_t nE = m_bwt_s.backward_search_1_count(b, s_value);

        return bwt_interval(s_int.left() + start, s_int.left() + start + nE - 1);
    }

    uint64_t min_P_in_S(bwt_interval& I, uint64_t s_value) {
        return min_forward(I, s_value, m_bwt_s, m_bwt_o, m_bwt_p);
    }

    uint64_t next_P_in_S(bwt_interval& I, uint64_t s_value, uint64_t p_value) {
        return next_forward(I, s_value, p_value, m_max_p, m_bwt_s, m_bwt_o, m_bwt_p);
    }

    uint64_t min_O_in_SP(bwt_interval& I) {
        return I.begin(m_bwt_o);
    }

    uint64_t next_O_in_SP(bwt_interval& I, uint64_t O) {
        if (O > m_max_o)
            return 0;
        return I.next_value(O, m_bwt_o);
    }

    bool there_are_O_in_SP(bwt_interval& I) {
        return I.get_cur_value() != I.end();
    }

    bwt_interval open_POS() {
        return bwt_interval(1, m_n_triples);
    }

    uint64_t min_P(bwt_interval& I) {
        return I.begin(m_bwt_p);
    }

    uint64_t next_P(bwt_interval& I, uint64_t p_value) {
        if (p_value > m_max_p)
            return 0;

        return I.next_value(p_value, m_bwt_p);
    }

    bwt_interval down_P(uint64_t p_value) {
        std::pair<uint64_t, uint64_t> i = init_P(p_value);
        return bwt_interval(i.first, i.second);
    }

    bwt_interval down_P_O(bwt_interval& p_int, uint64_t p_value, uint64_t o_value) {
        std::pair<uint64_t, uint64_t> q = p_int.get_stored_values();
        uint64_t b = q.first;
        if (q.first != o_value) {
            const auto interval = init_PO(p_value, o_value);
            return bwt_interval(interval.first, interval.second);
        }
        uint64_t start = q.second;
        if (start + 1 == p_int.size()) {
            return bwt_interval(p_int.right(), p_int.right());
        }
        uint64_t nE = m_bwt_p.backward_search_1_count(b, p_value);

        return bwt_interval(p_int.left() + start, p_int.left() + start + nE - 1);
    }

    uint64_t min_O_in_P(bwt_interval& p_int, uint64_t p_value) {
        return min_forward(p_int, p_value, m_bwt_p, m_bwt_s, m_bwt_o);
    }

    uint64_t next_O_in_P(bwt_interval& I, uint64_t p_value, uint64_t o_value) {
        return next_forward(I, p_value, o_value, m_max_o, m_bwt_p, m_bwt_s, m_bwt_o);
    }

    uint64_t min_S_in_PO(bwt_interval& I) {
        return I.begin(m_bwt_s);
    }

    uint64_t next_S_in_PO(bwt_interval& I, uint64_t s_value) {
        if (s_value > m_max_s)
            return 0;
        return I.next_value(s_value, m_bwt_s);
    }

    bool there_are_S_in_PO(bwt_interval& I) {
        return I.get_cur_value() != I.end();
    }

    bwt_interval open_OSP() {
        return bwt_interval(1, m_n_triples);
    }

    uint64_t min_O(bwt_interval& I) {
        return I.begin(m_bwt_o);
    }

    uint64_t next_O(bwt_interval& I, uint64_t o_value) {
        if (o_value > m_max_o)
            return 0;

        uint64_t nextv = I.next_value(o_value, m_bwt_o);
        if (nextv == 0)
            return 0;
        else
            return nextv;
    }

    bwt_interval down_O(uint64_t o_value) {
        std::pair<uint64_t, uint64_t> i = init_O(o_value);
        return bwt_interval(i.first, i.second);
    }

    bwt_interval down_O_S(bwt_interval& o_int, uint64_t o_value, uint64_t s_value) {
        std::pair<uint64_t, uint64_t> q = o_int.get_stored_values();
        uint64_t b = q.first;
        if (q.first != s_value) {
            const auto interval = init_SO(s_value, o_value);
            return bwt_interval(interval.first, interval.second);
        }
        uint64_t start = q.second;
        if (start + 1 == o_int.size()) {
            return bwt_interval(o_int.right(), o_int.right());
        }
        uint64_t nE = m_bwt_o.backward_search_1_count(b, o_value);

        return bwt_interval(o_int.left() + start, o_int.left() + start + nE - 1);
    }

    uint64_t min_S_in_O(bwt_interval& o_int, uint64_t o_value) {
        return min_forward(o_int, o_value, m_bwt_o, m_bwt_p, m_bwt_s);
    }

    uint64_t next_S_in_O(bwt_interval& I, uint64_t o_value, uint64_t s_value) {
        return next_forward(I, o_value, s_value, m_max_s, m_bwt_o, m_bwt_p, m_bwt_s);
    }

    uint64_t min_P_in_OS(bwt_interval& I) {
        return I.begin(m_bwt_p);
    }

    uint64_t next_P_in_OS(bwt_interval& I, uint64_t p_value) {
        if (p_value > m_max_p)
            return 0;
        return I.next_value(p_value, m_bwt_p);
    }

    bool there_are_P_in_OS(bwt_interval& I) {
        return I.get_cur_value() != I.end();
    }

    template <class BWT>
    void approx_intersect_bwd(const size_type k, const bwt_interval& I, const BWT& bwt_tgt,
                              std::vector<size_type>& res) {
        cgd::ring::detail::approx_intersect_bwd(k, I, bwt_tgt, res);
    }

    template <class BWT_SRC, class BWT_TGT>
    inline void approx_intersect_fwd(const size_type k, const value_type src_value, const BWT_SRC& bwt_src,
                                     const BWT_TGT& bwt_tgt, std::vector<size_type>& res) {
        cgd::ring::detail::approx_intersect_fwd(k, src_value, bwt_src, bwt_tgt, res);
    }

    inline std::vector<size_type> ai_bwd_S(const size_type k, const bwt_interval& I) {
        std::vector<size_type> res(1ULL << k);
        approx_intersect_bwd(k, I, m_bwt_s, res);
        return res;
    }

    inline std::vector<size_type> ai_bwd_P(const size_type k, const bwt_interval& I) {
        std::vector<size_type> res(1ULL << k);
        approx_intersect_bwd(k, I, m_bwt_p, res);
        return res;
    }

    inline std::vector<size_type> ai_bwd_O(const size_type k, const bwt_interval& I) {
        std::vector<size_type> res(1ULL << k);
        approx_intersect_bwd(k, I, m_bwt_o, res);
        return res;
    }

    inline std::vector<size_type> ai_fwd_S(const size_type k, const value_type src_value) {
        std::vector<size_type> res(1ULL << k);
        approx_intersect_fwd(k, src_value, m_bwt_o, m_bwt_s, res);
        return res;
    }

    inline std::vector<size_type> ai_fwd_P(const size_type k, const value_type src_value) {
        std::vector<size_type> res(1ULL << k);
        approx_intersect_fwd(k, src_value, m_bwt_s, m_bwt_p, res);
        return res;
    }

    inline std::vector<size_type> ai_fwd_O(const size_type k, const value_type src_value) {
        std::vector<size_type> res(1ULL << k);
        approx_intersect_fwd(k, src_value, m_bwt_p, m_bwt_o, res);
        return res;
    }

    inline bool has_S(uint64_t s_value) const {
        return s_value != 0 && s_value <= m_max_s && m_bwt_o.get_C(s_value + 1) > m_bwt_o.get_C(s_value);
    }

    inline bool has_P(uint64_t p_value) const {
        return p_value != 0 && p_value <= m_max_p && m_bwt_s.get_C(p_value + 1) > m_bwt_s.get_C(p_value);
    }

    inline bool has_O(uint64_t o_value) const {
        return o_value != 0 && o_value <= m_max_o && m_bwt_p.get_C(o_value + 1) > m_bwt_p.get_C(o_value);
    }

    inline bool has_O_in_S(const bwt_interval& I, uint64_t o_value) const {
        return o_value != 0 && o_value <= m_max_o && I.contains(o_value, m_bwt_o);
    }

    inline bool has_O_in_PS(const bwt_interval& I, uint64_t o_value) const {
        return o_value != 0 && o_value <= m_max_o && I.contains(o_value, m_bwt_o);
    }

    inline bool has_S_in_P(const bwt_interval& I, uint64_t s_value) const {
        return s_value != 0 && s_value <= m_max_s && I.contains(s_value, m_bwt_s);
    }

    inline bool has_S_in_OP(const bwt_interval& I, uint64_t s_value) const {
        return s_value != 0 && s_value <= m_max_s && I.contains(s_value, m_bwt_s);
    }

    inline bool has_P_in_O(const bwt_interval& I, uint64_t p_value) const {
        return p_value != 0 && p_value <= m_max_p && I.contains(p_value, m_bwt_p);
    }

    inline bool has_P_in_SO(const bwt_interval& I, uint64_t p_value) const {
        return p_value != 0 && p_value <= m_max_p && I.contains(p_value, m_bwt_p);
    }

    inline bool has_O_in_SP(const bwt_interval& I, uint64_t o_value) const {
        return o_value != 0 && o_value <= m_max_o && I.contains(o_value, m_bwt_o);
    }

    inline bool has_S_in_PO(const bwt_interval& I, uint64_t s_value) const {
        return s_value != 0 && s_value <= m_max_s && I.contains(s_value, m_bwt_s);
    }

    inline bool has_P_in_OS(const bwt_interval& I, uint64_t p_value) const {
        return p_value != 0 && p_value <= m_max_p && I.contains(p_value, m_bwt_p);
    }

    inline bool has_P_in_S(uint64_t s_value, uint64_t p_value) const {
        if (p_value == 0 || p_value > m_max_p || s_value == 0 || s_value > m_max_s) {
            return false;
        }
        const uint64_t l = m_bwt_s.get_C(p_value);
        const uint64_t r_excl = m_bwt_s.get_C(p_value + 1);
        return l < r_excl && m_bwt_s.range_contains(s_value, l, r_excl - 1);
    }

    inline bool has_O_in_P(uint64_t p_value, uint64_t o_value) const {
        if (o_value == 0 || o_value > m_max_o || p_value == 0 || p_value > m_max_p) {
            return false;
        }
        const uint64_t l = m_bwt_p.get_C(o_value);
        const uint64_t r_excl = m_bwt_p.get_C(o_value + 1);
        return l < r_excl && m_bwt_p.range_contains(p_value, l, r_excl - 1);
    }

    inline bool has_S_in_O(uint64_t o_value, uint64_t s_value) const {
        if (s_value == 0 || s_value > m_max_s || o_value == 0 || o_value > m_max_o) {
            return false;
        }
        const uint64_t l = m_bwt_o.get_C(s_value);
        const uint64_t r_excl = m_bwt_o.get_C(s_value + 1);
        return l < r_excl && m_bwt_o.range_contains(o_value, l, r_excl - 1);
    }
};

using compressed_index = index<bwt_rrr, bwt_rrr>;
using plain_index = index<bwt_plain, bwt_plain>;
using byte_index = index<byte_bwt<>, byte_bwt<>>;
using compressed_byte_index = index<compressed_byte_bwt, compressed_byte_bwt>;

} // namespace ring

#endif // CGD_RING_INDEX_HPP
