/*
 * Copyright (C) 2023 Adrián Gómez Brandón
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

#ifndef CGD_CLTJ_QUERY_METATRIE_ITERATOR_HPP
#define CGD_CLTJ_QUERY_METATRIE_ITERATOR_HPP

#include <cgd/ltj/triple_pattern.hpp>
#include <cgd/cltj/config.hpp>
#include <vector>
#include <cgd/ltj/traits.hpp>

namespace cgd::cltj {

using cgd::ltj::triple_pattern;

template <class index_scheme_t, class var_t, class cons_t> class metatrie_iterator {
  public:
    typedef cons_t value_type;
    typedef var_t var_type;
    typedef index_scheme_t index_scheme_type;
    typedef uint64_t size_type;

    typedef struct {
        std::array<size_type, 2> it;
        size_type cnt;
        size_type beg;
        size_type end;
    } level_data_type;
    typedef std::array<level_data_type, 4> status_type;
    typedef std::array<bool, 4> redo_array_type;

  private:
    const triple_pattern* m_ptr_triple_pattern;
    index_scheme_type* m_ptr_index; // TODO: should be const
    bool m_is_empty = false;
    size_type m_nfixed = 0;
    std::array<cgd::rdf::state_type, 3> m_fixed;

    std::array<size_type, 3> m_path_label;

    size_type m_trie_i = 0;
    size_type m_status_i = 0;
    status_type m_status;
    redo_array_type m_redo;

    void copy(const metatrie_iterator& o) {
        m_ptr_triple_pattern = o.m_ptr_triple_pattern;
        m_ptr_index = o.m_ptr_index;
        m_nfixed = o.m_nfixed;
        m_fixed = o.m_fixed;
        m_is_empty = o.m_is_empty;
        m_trie_i = o.m_trie_i;
        m_status_i = o.m_status_i;
        m_status = o.m_status;
        m_redo = o.m_redo;
        m_path_label = o.m_path_label;
    }

    void print_status() {
        std::cout << "fixed: " << m_nfixed << std::endl;
        for (int i = 0; i < m_status.size(); ++i) {
            std::cout << "it0=" << m_status[i].it[0] << " it1=" << m_status[i].it[1] << " cnt=" << m_status[i].cnt
                      << " beg=" << m_status[i].beg << " end=" << m_status[i].end << std::endl;
        }
    }

    void print_redo() {
        for (int i = 0; i < m_redo.size(); ++i) {
            std::cout << m_redo[i] << " ";
        }
        std::cout << std::endl;
    }

    void print_path() {
        std::cout << "Current path: ";
        for (int i = 0; i < m_nfixed; i++)
            std::cout << m_path_label[i] << " ";
        std::cout << std::endl;
    }

    void process_constants() {
        if (!m_ptr_triple_pattern->s_is_variable()) {
            if (!exists(cgd::rdf::s, m_ptr_triple_pattern->term_s.value)) {
                m_is_empty = true;
                return;
            }
            m_path_label[m_nfixed] = m_ptr_triple_pattern->term_s.value;
            down(cgd::rdf::s);
        }

        if (!m_ptr_triple_pattern->p_is_variable()) {
            if (!exists(cgd::rdf::p, m_ptr_triple_pattern->term_p.value)) {
                m_is_empty = true;
                return;
            }
            m_path_label[m_nfixed] = m_ptr_triple_pattern->term_p.value;
            down(cgd::rdf::p);
        }

        if (!m_ptr_triple_pattern->o_is_variable()) {
            if (!exists(cgd::rdf::o, m_ptr_triple_pattern->term_o.value)) {
                m_is_empty = true;
                return;
            }
            m_path_label[m_nfixed] = m_ptr_triple_pattern->term_o.value;
            down(cgd::rdf::o);
        }
    }

    void choose_trie(cgd::rdf::state_type state) {
        if (m_nfixed == 0) {
            m_trie_i = 2 * state;
            m_status_i = 0;
        } else if (m_nfixed == 1) {
            if (state == cgd::rdf::s) { // Fix variables
                m_trie_i = (m_fixed[m_nfixed - 1] == cgd::rdf::o) ? 4 : 3;
                m_status_i = (m_fixed[m_nfixed - 1] == cgd::rdf::o) ? 0 : 1;
            } else if (state == cgd::rdf::p) {
                m_trie_i = (m_fixed[m_nfixed - 1] == cgd::rdf::s) ? 0 : 5;
                m_status_i = (m_fixed[m_nfixed - 1] == cgd::rdf::s) ? 0 : 1;
            } else {
                m_trie_i = (m_fixed[m_nfixed - 1] == cgd::rdf::p) ? 2 : 1;
                m_status_i = (m_fixed[m_nfixed - 1] == cgd::rdf::p) ? 0 : 1;
            }
        }
    }

    size_type trie_switch() {
        size_type fti = cgd::cltj::ts_full_map[m_trie_i / 2]; // full trie index
        const auto* trie = m_ptr_index->get_trie(fti);   // switches to the corresponding trie
        // Now gets down using the labels of the current path, reversed
        size_type p0; // position in first level
        switch (m_fixed[m_nfixed - 1]) {
        case cgd::rdf::s:
            p0 = m_ptr_index->pos_subject(m_path_label[m_nfixed - 1]);
            break;
        case cgd::rdf::p:
            p0 = m_path_label[m_nfixed - 1] - 1;
            break;
        case cgd::rdf::o:
            p0 = m_ptr_index->pos_object(m_path_label[m_nfixed - 1]);
            break;
        }
        // descend to the next level
        size_type cur_node = trie->nodeselect(p0, 0); // no root -> gap = 0
        size_type cnt = trie->children(cur_node);
        size_type beg = trie->first_child(cur_node);
        size_type end = beg + cnt - 1;
        auto p = trie->binary_search_seek(m_path_label[m_nfixed - 2], beg, end);
        cur_node = trie->nodeselect(p.second, m_ptr_index->gaps[fti / 2]); // no root -> gap = nodes in first level
        return cur_node;
    }

  public:
    const size_type& nfixed = m_nfixed;

    inline bool is_variable_subject(var_type var) const {
        return m_ptr_triple_pattern->term_s.is_variable && var == m_ptr_triple_pattern->term_s.value;
    }

    inline bool is_variable_predicate(var_type var) const {
        return m_ptr_triple_pattern->term_p.is_variable && var == m_ptr_triple_pattern->term_p.value;
    }

    inline bool is_variable_object(var_type var) const {
        return m_ptr_triple_pattern->term_o.is_variable && var == m_ptr_triple_pattern->term_o.value;
    }

    inline bool is_empty() {
        return m_is_empty;
    }

    inline size_type parent() const;

    metatrie_iterator() = default;
    metatrie_iterator(const triple_pattern* triple, index_scheme_type* index) {
        m_ptr_triple_pattern = triple;
        m_ptr_index = index;

        if (m_ptr_index->empty()) {
            m_is_empty = true;
            return;
        }

        m_status[0].it[0] = 0;
        m_status[0].it[1] = 0;
        m_status[0].beg = 1;
        m_status[0].end = 0;
        m_status[0].cnt = 1;
        m_redo[0] = true;
        m_redo[1] = true;
        m_redo[2] = true;
        m_redo[3] = true;

        process_constants();
    }

    const triple_pattern* get_triple_pattern() const {
        return m_ptr_triple_pattern;
    }

    metatrie_iterator(const metatrie_iterator& o) {
        copy(o);
    }

    metatrie_iterator(metatrie_iterator&& o) {
        *this = std::move(o);
    }

    metatrie_iterator& operator=(const metatrie_iterator& o) {
        if (this != &o) {
            copy(o);
        }
        return *this;
    }

    metatrie_iterator& operator=(metatrie_iterator&& o) {
        if (this != &o) {
            m_ptr_triple_pattern = std::move(o.m_ptr_triple_pattern);
            m_ptr_index = std::move(o.m_ptr_index);
            m_nfixed = std::move(o.m_nfixed);
            m_fixed = std::move(o.m_fixed);
            m_is_empty = std::move(o.m_is_empty);
            m_trie_i = std::move(o.m_trie_i);
            m_status_i = std::move(o.m_status_i);
            m_status = std::move(o.m_status);
            m_redo = std::move(o.m_redo);
            m_path_label = std::move(o.m_path_label);
        }
        return *this;
    }

    void swap(metatrie_iterator& o) {
        std::swap(m_ptr_triple_pattern, o.m_ptr_triple_pattern);
        std::swap(m_ptr_index, o.m_ptr_index);
        std::swap(m_nfixed, o.m_nfixed);
        std::swap(m_fixed, o.m_fixed);
        std::swap(m_is_empty, o.m_is_empty);
        std::swap(m_trie_i, o.m_trie_i);
        std::swap(m_status_i, o.m_status_i);
        std::swap(m_status, o.m_status);
        std::swap(m_redo, o.m_redo);
        std::swap(m_path_label, o.m_path_label);
    }

    void down(cgd::rdf::state_type state) {
        ++m_nfixed;
        m_fixed[m_nfixed - 1] = state;

        if (m_nfixed == 1) {
            const auto* trie = m_ptr_index->get_trie(m_trie_i);
            auto pos = m_status[m_nfixed].beg;
            m_status[m_nfixed].it[0] = trie->nodeselect(pos, 0); // no root -> gap = 0
            trie = m_ptr_index->get_trie(m_trie_i + 1);
            m_status[m_nfixed].it[1] = trie->nodeselect(pos, 0); // no root -> gap = 0
        } else if (m_nfixed == 2) {
            if (!m_status_i) {
                const auto* trie = m_ptr_index->get_trie(m_trie_i);
                auto pos = m_status[m_nfixed].beg;
                m_status[m_nfixed].it[m_status_i] = trie->nodeselect(pos, m_ptr_index->gaps[m_trie_i / 2]);
            } else {
                size_type switch_node = trie_switch();
                m_status[m_nfixed].it[m_status_i] = switch_node;
            }
        }
    }

    void leap_done() {
        m_redo[m_nfixed] = true;
    }

    void down(var_type var, value_type c) {
        m_path_label[m_nfixed] = c;

        cgd::rdf::state_type state;
        if (is_variable_subject(var)) {
            state = cgd::rdf::s;
        } else if (is_variable_predicate(var)) {
            state = cgd::rdf::p;
        } else {
            state = cgd::rdf::o;
        }
        down(state);
    };

    void up(var_type var) {
        --m_nfixed;
    };

    bool exists(cgd::rdf::state_type state, size_type c) {
        if (c == 0) {
            return false;
        }
        choose_trie(state);
        if (m_nfixed == 0) { // we don't use tries, just the bitvectors
            switch (state) {
            case cgd::rdf::s:
                if (c > m_ptr_index->max_subject())
                    return false;
                if (m_ptr_index->next_subject(c) != c)
                    return false;
                m_status[m_nfixed + 1].beg = m_ptr_index->pos_subject(c);
                m_redo[m_nfixed] = false;
                break;
            case cgd::rdf::p:
                if (c > m_ptr_index->max_predicate())
                    return false;
                m_status[m_nfixed + 1].beg = c - 1;
                m_redo[m_nfixed] = false;
                break;
            case cgd::rdf::o:
                if (c > m_ptr_index->max_object())
                    return false;
                if (m_ptr_index->next_object(c) != c)
                    return false;
                m_status[m_nfixed + 1].beg = m_ptr_index->pos_object(c);
                m_redo[m_nfixed] = false;
                break;
            }
        } else {
            size_type cnt, beg, end;
            const auto* trie = m_ptr_index->get_trie(m_trie_i);
            if (m_status_i && m_nfixed == 2) { // partial trie
                size_type fti = cgd::cltj::ts_full_map[m_trie_i / 2];
                trie = m_ptr_index->get_trie(fti); // switches to the corresponding trie
            }
            cnt = trie->children(parent());
            // auto child = trie->child(parent(), 1)
            beg = trie->first_child(parent());
            end = beg + cnt - 1;
            auto p = trie->binary_search_seek(c, beg, end);
            if (p.second > end or p.first != c)
                return false;
            m_status[m_nfixed + 1].beg = p.second;
            m_status[m_nfixed + 1].end = end;
            m_status[m_nfixed + 1].cnt = cnt;
            m_redo[m_nfixed] = false;
        }
        return true;
    }

    value_type leap(var_type var, size_type c = -1ULL) { // Return the minimum in the range
        // If c=-1 we need to get the minimum value for the current level.

        cgd::rdf::state_type state = cgd::rdf::o;
        if (is_variable_subject(var)) {
            state = cgd::rdf::s;
        } else if (is_variable_predicate(var)) {
            state = cgd::rdf::p;
        }
        choose_trie(state);

        if (m_nfixed == 0) {
            value_type value;
            switch (state) {
            case cgd::rdf::s:
                if (c == -1ULL) {
                    value = m_ptr_index->next_subject(1);
                    m_status[m_nfixed + 1].beg = 0;
                } else {
                    if (c > m_ptr_index->max_subject())
                        return 0;
                    value = m_ptr_index->next_subject(c);
                    if (value > m_ptr_index->max_subject())
                        return 0;
                    m_status[m_nfixed + 1].beg = m_ptr_index->pos_subject(value);
                }
                break;
            case cgd::rdf::p:
                if (c == -1ULL) {
                    value = 1;
                    m_status[m_nfixed + 1].beg = 0;
                } else {
                    if (c > m_ptr_index->max_predicate())
                        return 0;
                    value = c;
                    m_status[m_nfixed + 1].beg = c - 1;
                }
                break;
            case cgd::rdf::o:
                if (c == -1ULL) {
                    value = m_ptr_index->next_object(1);
                    m_status[m_nfixed + 1].beg = 0;
                } else {
                    if (c > m_ptr_index->max_object())
                        return 0;
                    value = m_ptr_index->next_object(c);
                    if (value > m_ptr_index->max_object())
                        return 0;
                    m_status[m_nfixed + 1].beg = m_ptr_index->pos_object(value);
                }
                break;
            }
            return value;
        }
        const auto* trie = m_ptr_index->get_trie(m_trie_i);
        if (m_status_i && m_nfixed == 2) { // partial trie
            size_type fti = cgd::cltj::ts_full_map[m_trie_i / 2];
            trie = m_ptr_index->get_trie(fti); // switches to the corresponding trie
        }

        size_type beg, end;
        if (m_redo[m_nfixed]) { // First time of leap
            auto cnt = trie->children(parent());
            beg = trie->first_child(parent());
            end = beg + cnt - 1;
            m_status[m_nfixed + 1].beg = beg;
            m_status[m_nfixed + 1].end = end;
            // m_status[m_nfixed+1].it[0] = m_status[m_nfixed+1].it[1] = it;
            m_status[m_nfixed + 1].cnt = cnt;
            m_redo[m_nfixed] = false;
        } else {
            beg = m_status[m_nfixed + 1].beg;
            end = m_status[m_nfixed + 1].end;
        }
        size_type value;
        if (c == -1ULL) {
            value = trie->access(beg);
            m_status[m_nfixed + 1].beg = beg; // First position in the sequence
        } else {
            const auto p = trie->binary_search_seek(c, beg, end);
            if (p.second > end)
                return 0;
            value = p.first;
            m_status[m_nfixed + 1].beg = p.second; // Position of the first value gt c
        }

        return value;
    }

    bool in_last_level() {
        return m_nfixed == 2;
    }

    inline size_type children(cgd::rdf::state_type state) const {
        size_type t_i, s_i = 0;
        if (m_nfixed == 0)
            return m_ptr_index->gaps[state];
        if (m_nfixed == 1) {
            if (state == cgd::rdf::s) { // Fix variables
                t_i = (m_fixed[m_nfixed - 1] == cgd::rdf::o) ? 4 : 3;
                s_i = (m_fixed[m_nfixed - 1] == cgd::rdf::o) ? 0 : 1;
            } else if (state == cgd::rdf::p) {
                t_i = (m_fixed[m_nfixed - 1] == cgd::rdf::s) ? 0 : 5;
                s_i = (m_fixed[m_nfixed - 1] == cgd::rdf::s) ? 0 : 1;
            } else {
                t_i = (m_fixed[m_nfixed - 1] == cgd::rdf::p) ? 2 : 1;
                s_i = (m_fixed[m_nfixed - 1] == cgd::rdf::p) ? 0 : 1;
            }
        } else {
            t_i = m_trie_i;                    // Previously decided
            s_i = m_status_i;                  // Previously decided
            if (m_status_i && m_nfixed == 2) { // partial trie
                t_i = cgd::cltj::ts_full_map[m_trie_i / 2];
            }
        }
        auto trie = m_ptr_index->get_trie(t_i);
        auto it = m_status[m_nfixed].it[s_i];
        return trie->children(it);
    }

    inline size_type interval_length(var_type var) const {
        cgd::rdf::state_type state = cgd::rdf::o;
        if (is_variable_subject(var)) {
            state = cgd::rdf::s;
        } else if (is_variable_predicate(var)) {
            state = cgd::rdf::p;
        }
        return children(state);
    }

    inline size_type subtree_size_fixed1(cgd::rdf::state_type state) const {
        size_type t_i, s_i;
        if (state == cgd::rdf::s) { // Fix variables
            t_i = (m_fixed[m_nfixed - 1] == cgd::rdf::o) ? 4 : 3;
            s_i = (m_fixed[m_nfixed - 1] == cgd::rdf::o) ? 0 : 1;
        } else if (state == cgd::rdf::p) {
            t_i = (m_fixed[m_nfixed - 1] == cgd::rdf::s) ? 0 : 5;
            s_i = (m_fixed[m_nfixed - 1] == cgd::rdf::s) ? 0 : 1;
        } else {
            t_i = (m_fixed[m_nfixed - 1] == cgd::rdf::p) ? 2 : 1;
            s_i = (m_fixed[m_nfixed - 1] == cgd::rdf::p) ? 0 : 1;
        }

        // we always use the full trie
        // if s_i = 1 then we move to the full trie
        const auto* trie = m_ptr_index->get_trie(t_i - s_i);
        auto it = m_status[m_nfixed].it[0];
        size_type leftmost_leaf, rightmost_leaf;

        // Count children
        auto cnt = trie->children(it);
        // it is a node of the first level of the full trie t_i - s_i, so its children are found
        // with the gap of that trie (nodes in its first level)
        const auto root_gap = m_ptr_index->gaps[(t_i - s_i) / 2];
        // Leftmost
        auto first = trie->child(it, 1, root_gap);
        leftmost_leaf = trie->first_child(first);
        // Rightmost
        it = trie->child(it, cnt, root_gap);
        cnt = trie->children(it);
        rightmost_leaf = trie->first_child(it) + cnt - 1;
        return rightmost_leaf - leftmost_leaf + 1;
    }

    inline size_type subtree_size_fixed2() const {
        const auto* trie = m_ptr_index->get_trie(m_trie_i);
        if (m_status_i && m_nfixed == 2) { // partial trie
            size_type fti = cgd::cltj::ts_full_map[m_trie_i / 2];
            trie = m_ptr_index->get_trie(fti); // switches to the corresponding trie
        }
        auto it = m_status[m_nfixed].it[m_status_i];
        return trie->children(it);
    }

    template <class Callback>
    inline bool for_each_child(Callback&& cb) const {
        size_type t_i = m_trie_i;
        if (m_nfixed == 2 && m_status_i == 1) {
            t_i = cgd::cltj::ts_full_map[t_i / 2];
        }
        const auto* trie = m_ptr_index->get_trie(t_i);
        uint32_t cnt = trie->children(parent());
        size_type beg = trie->first_child(parent());
        return trie->for_each_child(beg, cnt, std::forward<Callback>(cb));
    }

    template <class Callback>
    inline bool for_each_seek_all(var_type, Callback&& cb) const {
        return for_each_child(std::forward<Callback>(cb));
    }

    std::vector<uint64_t> seek_all(var_type x_j) {
        std::vector<uint64_t> results;
        size_type t_i = m_trie_i;
        if (m_nfixed == 2 && m_status_i == 1) {
            t_i = cgd::cltj::ts_full_map[t_i / 2];
        }
        const auto* trie = m_ptr_index->get_trie(t_i);
        uint32_t cnt = trie->children(parent());
        results.reserve(cnt);
        for_each_child([&](uint32_t val) {
            results.push_back(val);
        });
        return results;
    }
};

template <class index_scheme_t, class var_t, class cons_t>
uint64_t metatrie_iterator<index_scheme_t, var_t, cons_t>::parent() const {
    return m_status[m_nfixed].it[m_status_i];
}

} // namespace ltj

#endif // CGD_CLTJ_QUERY_METATRIE_ITERATOR_HPP
