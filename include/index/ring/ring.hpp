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

#ifndef RING_INDEX_HPP
#define RING_INDEX_HPP

#include <algorithm>
#include <cstdint>
#include <iosfwd>
#include <queue>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include <cds/ring_bwt.hpp>
#include <cds/ring_bwt_interval.hpp>
#include <rdf/types.hpp>

namespace ring {

template <class bwt_so_t = bwt<>, class bwt_p_t = bwt_plain> class ring {
  public:
    typedef uint64_t size_type;
    typedef uint64_t value_type;
    typedef bwt_so_t bwt_type;
    typedef bwt_p_t bwt_p_type;
    typedef rdf::spo_triple spo_triple_type;

  private:
    bwt_type m_bwt_s;
    bwt_p_type m_bwt_p;
    bwt_type m_bwt_o;

    size_type m_max_s = 0;
    size_type m_max_p = 0;
    size_type m_max_o = 0;
    size_type m_n_triples = 0;

  public:
    ring() = default;

    ring(std::vector<spo_triple_type>& D) {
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
        auto I = m_bwt_s.backward_step(p_int.left(), p_int.right(), s);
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

    bwt_interval open_OPS() {
        return bwt_interval(1, m_n_triples);
    }

    bwt_interval down_O_P(bwt_interval& o_int, uint64_t p) {
        auto I = m_bwt_p.backward_step(o_int.left(), o_int.right(), p);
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

    bwt_interval open_SOP() {
        return bwt_interval(1, m_n_triples);
    }

    bwt_interval down_S_O(bwt_interval& s_int, uint64_t o) {
        std::pair<uint64_t, uint64_t> I = m_bwt_o.backward_step(s_int.left(), s_int.right(), o);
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
        if (q.first == (uint64_t)-1) {
            q = m_bwt_s.select_next(p_value, s_value, m_bwt_o.nElems(s_value));
            b = m_bwt_s.bsearch_C(q.first) - 1;
        }
        uint64_t nE = m_bwt_s.rank(b + 1, s_value) - m_bwt_s.rank(b, s_value);
        uint64_t start = q.second;

        return bwt_interval(s_int.left() + start, s_int.left() + start + nE - 1);
    }

    uint64_t min_P_in_S(bwt_interval& I, uint64_t s_value);

    uint64_t next_P_in_S(bwt_interval& I, uint64_t s_value, uint64_t p_value);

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
        if (q.first == (uint64_t)-1) {
            q = m_bwt_p.select_next(o_value, p_value, m_bwt_s.nElems(p_value));
            b = m_bwt_p.bsearch_C(q.first) - 1;
        }
        uint64_t nE = m_bwt_p.rank(b + 1, p_value) - m_bwt_p.rank(b, p_value);
        uint64_t start = q.second;

        return bwt_interval(p_int.left() + start, p_int.left() + start + nE - 1);
    }

    uint64_t min_O_in_P(bwt_interval& p_int, uint64_t p_value) {
        std::pair<uint64_t, uint64_t> q;
        q = m_bwt_p.select_next(1, p_value, m_bwt_s.nElems(p_value));
        uint64_t b = m_bwt_p.bsearch_C(q.first) - 1;
        p_int.set_stored_values(b, q.second);
        return b;
    }

    uint64_t next_O_in_P(bwt_interval& I, uint64_t p_value, uint64_t o_value) {
        if (o_value > m_max_o)
            return 0;

        std::pair<uint64_t, uint64_t> q;
        q = m_bwt_p.select_next(o_value, p_value, m_bwt_s.nElems(p_value));
        if (q.first == 0 && q.second == 0)
            return 0;

        uint64_t b = m_bwt_p.bsearch_C(q.first) - 1;
        I.set_stored_values(b, q.second);
        return b;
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
        if (q.first == (uint64_t)-1) {
            q = m_bwt_o.select_next(s_value, o_value, m_bwt_p.nElems(o_value));
            b = m_bwt_o.bsearch_C(q.first) - 1;
        }
        uint64_t nE = m_bwt_o.rank(b + 1, o_value) - m_bwt_o.rank(b, o_value);
        uint64_t start = q.second;

        return bwt_interval(o_int.left() + start, o_int.left() + start + nE - 1);
    }

    uint64_t min_S_in_O(bwt_interval& o_int, uint64_t o_value);

    uint64_t next_S_in_O(bwt_interval& I, uint64_t o_value, uint64_t s_value);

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

        typedef typename BWT::wm_type::node_type node_type;
        struct nr_type {
            node_type node;
            sdsl::range_type range;
        };

        nr_type v;
        sdsl::range_type left_range, right_range;
        size_type rnk = 0, i = 0;

        const auto& wm = bwt_tgt.get_wm();
        std::queue<nr_type> nodes;
        nodes.emplace(nr_type{wm.root(), {I.left(), I.right()}});
        while (!nodes.empty()) {
            v = nodes.front();
            nodes.pop();
            if (v.node.level < k) {
                auto children = wm.my_expand(v.node, v.range, left_range, right_range, rnk);
                nodes.emplace(nr_type{children[0], left_range});
                nodes.emplace(nr_type{children[1], right_range});
            } else {
                res[i++] = sdsl::size(v.range);
            }
        }
    }

    template <class BWT_SRC, class BWT_TGT>
    inline void approx_intersect_fwd(const size_type k, const value_type src_value, const BWT_SRC& bwt_src,
                                     const BWT_TGT& bwt_tgt, std::vector<size_type>& res) {

        typedef typename BWT_TGT::wm_type::node_type node_type;
        node_type v;
        size_type rnk, p_rnk = 0, i = 0;

        const auto& wm = bwt_tgt.get_wm();
        // Get the size of each wavelet-matrix partition.
        std::queue<node_type> nodes;
        nodes.emplace(wm.root());
        while (!nodes.empty()) {
            v = nodes.front();
            nodes.pop();
            if (v.level < k) {
                auto children = wm.expand(v);
                nodes.emplace(children[0]);
                nodes.emplace(children[1]);
            } else {
                res[i++] = v.size;
            }
        }

        // Map each partition to the source range.
        size_type r, l = 0;
        for (i = 0; i < res.size(); ++i) {
            r = res[i] + l;
            rnk = bwt_src.ranky(r, src_value);
            res[i] = rnk - p_rnk;
            p_rnk = rnk;
            l = r;
        }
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
};

template <class bwt_so_t, class bwt_sp_t>
uint64_t ring<bwt_so_t, bwt_sp_t>::min_P_in_S(bwt_interval& I, uint64_t s_value) {
    std::pair<uint64_t, uint64_t> q;
    q = m_bwt_s.select_next(1, s_value, m_bwt_o.nElems(s_value));
    uint64_t b = m_bwt_s.bsearch_C(q.first) - 1;
    I.set_stored_values(b, q.second);
    return b;
}

template <> uint64_t ring<bwt<>>::min_P_in_S(bwt_interval& I, uint64_t) {
    uint64_t s_aux = I.left();
    std::pair<uint64_t, uint64_t> o_r = m_bwt_o.inverse_select(s_aux);
    uint64_t p = m_bwt_p[m_bwt_p.get_C(o_r.second) + o_r.first];
    I.set_stored_values(p, 0);
    return p;
}

template <> uint64_t ring<bwt_rrr>::min_P_in_S(bwt_interval& I, uint64_t) {
    uint64_t s_aux = I.left();
    std::pair<uint64_t, uint64_t> o_r = m_bwt_o.inverse_select(s_aux);
    uint64_t p = m_bwt_p[m_bwt_p.get_C(o_r.second) + o_r.first];
    I.set_stored_values(p, 0);
    return p;
}

template <class bwt_so_t, class bwt_sp_t>
uint64_t ring<bwt_so_t, bwt_sp_t>::next_P_in_S(bwt_interval& I, uint64_t s_value, uint64_t p_value) {
    if (p_value > m_max_p)
        return 0;

    std::pair<uint64_t, uint64_t> q;
    q = m_bwt_s.select_next(p_value, s_value, m_bwt_o.nElems(s_value));
    if (q.first == 0 && q.second == 0) {
        return 0;
    }

    uint64_t b = m_bwt_s.bsearch_C(q.first) - 1;
    I.set_stored_values(b, q.second);
    return b;
}

template <> uint64_t ring<bwt<>>::next_P_in_S(bwt_interval& I, uint64_t s_value, uint64_t p_value) {
    if (p_value > m_max_p)
        return 0;

    uint64_t nValues = I.right() - I.left() + 1;
    uint64_t r_aux = m_bwt_s.rank(p_value, s_value);
    if (r_aux >= nValues)
        return 0;
    uint64_t p_aux = I.left();
    std::pair<uint64_t, uint64_t> o_r = m_bwt_o.inverse_select(p_aux + r_aux);
    uint64_t p = m_bwt_p[m_bwt_p.get_C(o_r.second) + o_r.first];
    I.set_stored_values(p, r_aux);
    return p;
}

template <> uint64_t ring<bwt_rrr>::next_P_in_S(bwt_interval& I, uint64_t s_value, uint64_t p_value) {
    if (p_value > m_max_p)
        return 0;

    uint64_t nValues = I.right() - I.left() + 1;
    uint64_t r_aux = m_bwt_s.rank(p_value, s_value);
    if (r_aux >= nValues)
        return 0;
    uint64_t p_aux = I.left();
    std::pair<uint64_t, uint64_t> o_r = m_bwt_o.inverse_select(p_aux + r_aux);
    uint64_t p = m_bwt_p[m_bwt_p.get_C(o_r.second) + o_r.first];
    I.set_stored_values(p, r_aux);
    return p;
}

template <class bwt_so_t, class bwt_sp_t>
uint64_t ring<bwt_so_t, bwt_sp_t>::min_S_in_O(bwt_interval& o_int, uint64_t o_value) {
    std::pair<uint64_t, uint64_t> q;
    q = m_bwt_o.select_next(1, o_value, m_bwt_p.nElems(o_value));
    uint64_t b = m_bwt_o.bsearch_C(q.first) - 1;
    o_int.set_stored_values(b, q.second);
    return b;
}

template <> uint64_t ring<bwt<>>::min_S_in_O(bwt_interval& o_int, uint64_t) {
    uint64_t o_aux = o_int.left();
    std::pair<uint64_t, uint64_t> p_r = m_bwt_p.inverse_select(o_aux);
    uint64_t s = m_bwt_s[m_bwt_s.get_C(p_r.second) + p_r.first];
    o_int.set_stored_values(s, 0);
    return s;
}

template <> uint64_t ring<bwt_rrr>::min_S_in_O(bwt_interval& o_int, uint64_t) {
    uint64_t o_aux = o_int.left();
    std::pair<uint64_t, uint64_t> p_r = m_bwt_p.inverse_select(o_aux);
    uint64_t s = m_bwt_s[m_bwt_s.get_C(p_r.second) + p_r.first];
    o_int.set_stored_values(s, 0);
    return s;
}

template <class bwt_so_t, class bwt_sp_t>
uint64_t ring<bwt_so_t, bwt_sp_t>::next_S_in_O(bwt_interval& I, uint64_t o_value, uint64_t s_value) {
    if (s_value > m_max_s)
        return 0;

    std::pair<uint64_t, uint64_t> q;
    q = m_bwt_o.select_next(s_value, o_value, m_bwt_p.nElems(o_value));
    if (q.first == 0 && q.second == 0)
        return 0;

    uint64_t b = m_bwt_o.bsearch_C(q.first) - 1;
    I.set_stored_values(b, q.second);
    return b;
}

template <> uint64_t ring<bwt<>>::next_S_in_O(bwt_interval& I, uint64_t o_value, uint64_t s_value) {
    if (s_value > m_max_s)
        return 0;

    uint64_t nValues = I.right() - I.left() + 1;
    uint64_t r_aux = m_bwt_o.rank(s_value, o_value);
    if (r_aux >= nValues)
        return 0;
    uint64_t o_aux = I.left();
    std::pair<uint64_t, uint64_t> p_r = m_bwt_p.inverse_select(o_aux + r_aux);
    uint64_t s = m_bwt_s[m_bwt_s.get_C(p_r.second) + p_r.first];
    I.set_stored_values(s, r_aux);
    return s;
}

template <> uint64_t ring<bwt_rrr>::next_S_in_O(bwt_interval& I, uint64_t o_value, uint64_t s_value) {
    if (s_value > m_max_s)
        return 0;

    uint64_t nValues = I.right() - I.left() + 1;
    uint64_t r_aux = m_bwt_o.rank(s_value, o_value);
    if (r_aux >= nValues)
        return 0;
    uint64_t o_aux = I.left();
    std::pair<uint64_t, uint64_t> p_r = m_bwt_p.inverse_select(o_aux + r_aux);
    uint64_t s = m_bwt_s[m_bwt_s.get_C(p_r.second) + p_r.first];
    I.set_stored_values(s, r_aux);
    return s;
}

typedef ring<bwt_rrr, bwt_rrr> c_ring;
typedef ring<bwt_plain, bwt_plain> ring_sel;

} // namespace ring

#endif // RING_INDEX_HPP
