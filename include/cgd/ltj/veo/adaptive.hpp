/*
 * Copyright (C) 2020 Adrián Gómez Brandón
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

#ifndef CGD_LTJ_VEO_ADAPTIVE_HPP
#define CGD_LTJ_VEO_ADAPTIVE_HPP

#include <cgd/ltj/predictor.hpp>
#include <cgd/ltj/triple_pattern.hpp>
#include <cgd/ltj/traits.hpp>
#include <list>
#include <stack>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace cgd::ltj {

namespace veo {

template <class ltj_iterator_t, class veo_trait_t = util::trait_size>
class adaptive {
  public:
    typedef ltj_iterator_t ltj_iter_type;
    typedef typename ltj_iter_type::var_type var_type;
    typedef uint64_t size_type;
    typedef typename ltj_iter_type::index_scheme_type index_scheme_type;

    typedef struct {
        var_type name;
        size_type weight;
        size_type pos;
        std::unordered_set<var_type> related;
        bool is_bound;
    } info_var_type;

    typedef std::list<size_type> list_type;
    typedef typename list_type::iterator list_iterator_type;

    typedef struct {
        size_type pos;
        size_type w;
    } update_type;

    typedef std::vector<update_type> version_type;

    typedef std::pair<size_type, var_type> pair_type;
    typedef veo_trait_t veo_trait_type;
    using predictor_type = detail::resolve_predictor_t<veo_trait_t, var_type, ltj_iter_type, index_scheme_type>;
    typedef std::unordered_map<var_type, std::vector<ltj_iter_type*>> var_to_iterators_type;
    typedef std::stack<version_type> versions_type;
    typedef std::stack<size_type> bound_type;

  private:
    const std::vector<triple_pattern>* m_ptr_triple_patterns = nullptr;
    const std::vector<ltj_iter_type>* m_ptr_iterators = nullptr;
    const var_to_iterators_type* m_ptr_var_iterators = nullptr;
    index_scheme_type* m_ptr_ring = nullptr;
    std::unordered_map<var_type, size_type> m_hash_table_position;
    std::vector<info_var_type> m_var_info;
    std::vector<var_type> m_lonely;
    size_type m_index = 0;
    list_type m_not_bound;
    bound_type m_bound;
    versions_type m_versions;

    bool var_to_vector(const var_type var) {
        const auto& iters = m_ptr_var_iterators->at(var);
        if (iters.size() == 1) {
            m_lonely.emplace_back(var);
            return false;
        } else {
            auto it = m_hash_table_position.find(var);
            if (it == m_hash_table_position.end()) {
                info_var_type info;
                info.name = var;
                info.weight = predictor_type::estimate(var, iters, m_ptr_ring);
                info.is_bound = false;
                info.pos = m_var_info.size();
                m_var_info.emplace_back(info);
                m_hash_table_position.insert({var, info.pos});
                m_not_bound.push_back(info.pos);
            }
            return true;
        }
    }

    void var_to_related(const var_type var, const var_type rel) {
        auto pos_var = m_hash_table_position[var];
        m_var_info[pos_var].related.insert(rel);
        auto pos_rel = m_hash_table_position[rel];
        m_var_info[pos_rel].related.insert(var);
    }

  public:
    adaptive() = default;

    adaptive(const std::vector<triple_pattern>* triple_patterns, const std::vector<ltj_iter_type>* iterators,
                 const var_to_iterators_type* var_iterators, index_scheme_type* r) {
        m_ptr_triple_patterns = triple_patterns;
        m_ptr_iterators = iterators;
        m_ptr_var_iterators = var_iterators;
        m_ptr_ring = r;

        // 1. Filling var_info with data about each variable
        for (const triple_pattern& triple_pattern : *m_ptr_triple_patterns) {
            bool s = false, p = false, o = false;
            var_type var_s{}, var_p{}, var_o{};
            if (triple_pattern.s_is_variable()) {
                var_s = (var_type)triple_pattern.term_s.value;
                s = var_to_vector(var_s);
            }
            if (triple_pattern.p_is_variable()) {
                var_p = (var_type)triple_pattern.term_p.value;
                p = var_to_vector(var_p);
            }
            if (triple_pattern.o_is_variable()) {
                var_o = (var_type)triple_pattern.term_o.value;
                o = var_to_vector(var_o);
            }

            if (s && p) {
                var_to_related(var_s, var_p);
            }
            if (s && o) {
                var_to_related(var_s, var_o);
            }
            if (p && o) {
                var_to_related(var_p, var_o);
            }
            if constexpr (!requires(const ltj_iter_type& it, var_type v) { it.is_backward_compatible(v); }) {
                // Lonely variables are bound last, in the order they were found. In a pattern (?s, p, ?o) where
                // both ?s and ?o are lonely and p is not, bind ?o before ?s: this follows the cycle s->p->o->s of
                // the full tries (pos), so that no trie switch is needed.
                if (triple_pattern.s_is_variable() && !s && triple_pattern.o_is_variable() && !o &&
                    !(triple_pattern.p_is_variable() && !p) && var_s != var_o && m_lonely.size() >= 2) {
                    std::swap(m_lonely[m_lonely.size() - 2], m_lonely[m_lonely.size() - 1]);
                }
            }
        }
        // For lonely pairs sharing a single 2-variable triple (e.g., (C, ?p, ?o) or (?s, ?p, C)),
        // order the backward-compatible variable first so Ring avoids a slow forward-step enumeration.
        if constexpr (requires(const ltj_iter_type& it, var_type v) { it.is_backward_compatible(v); }) {
            for (size_t i = 0; i + 1 < m_lonely.size(); ++i) {
                const auto& iters_a = m_ptr_var_iterators->at(m_lonely[i]);
                const auto& iters_b = m_ptr_var_iterators->at(m_lonely[i + 1]);
                if (iters_a.size() == 1 && iters_b.size() == 1 && iters_a[0] == iters_b[0]) {
                    if (!iters_a[0]->is_backward_compatible(m_lonely[i]) &&
                        iters_b[0]->is_backward_compatible(m_lonely[i + 1])) {
                        std::swap(m_lonely[i], m_lonely[i + 1]);
                    }
                }
            }
        }
        m_index = 0;
    }

    void swap(adaptive& o) {
        std::swap(m_ptr_triple_patterns, o.m_ptr_triple_patterns);
        std::swap(m_ptr_iterators, o.m_ptr_iterators);
        std::swap(m_ptr_var_iterators, o.m_ptr_var_iterators);
        std::swap(m_ptr_ring, o.m_ptr_ring);
        std::swap(m_hash_table_position, o.m_hash_table_position);
        std::swap(m_lonely, o.m_lonely);
        std::swap(m_index, o.m_index);
        std::swap(m_bound, o.m_bound);
        std::swap(m_versions, o.m_versions);
        std::swap(m_var_info, o.m_var_info);
        std::swap(m_not_bound, o.m_not_bound);
    }

    inline var_type next() {
        if (m_index < m_var_info.size()) { // No lonely
            size_type min = -1ULL;
            size_type min_fwd = -1ULL;
            list_iterator_type min_iter;
            // Lineal search on variables that are not is_bound
            for (auto iter = m_not_bound.begin(); iter != m_not_bound.end(); ++iter) {
                // Take the one with the smallest weight; on ties prefer fewer forward-step cursors
                const auto& v = m_var_info[*iter];
                if (v.weight < min) {
                    min = v.weight;
                    min_iter = iter;
                    if constexpr (requires(const ltj_iter_type& it, var_type var) { it.is_backward_compatible(var); }) {
                        size_type fwd = 0;
                        for (const auto* it_ptr : m_ptr_var_iterators->at(v.name)) {
                            if (!it_ptr->is_backward_compatible(v.name)) ++fwd;
                        }
                        min_fwd = fwd;
                    }
                } else if (v.weight == min) {
                    if constexpr (requires(const ltj_iter_type& it, var_type var) { it.is_backward_compatible(var); }) {
                        size_type fwd = 0;
                        for (const auto* it_ptr : m_ptr_var_iterators->at(v.name)) {
                            if (!it_ptr->is_backward_compatible(v.name)) ++fwd;
                        }
                        if (fwd < min_fwd || (fwd == min_fwd && *iter < *min_iter)) {
                            min_fwd = fwd;
                            min_iter = iter;
                        }
                    } else if (*iter < *min_iter) {
                        min_iter = iter;
                    }
                }
            }
            // Remove from list
            size_type min_pos = *min_iter;
            m_var_info[min_pos].is_bound = true;
            m_bound.emplace(min_pos);
            m_not_bound.erase(min_iter); // Remove the variable from a list of unbound variables
            ++m_index;
            return m_var_info[min_pos].name;
        } else {
            // Return the next lonely variable
            ++m_index;
            return m_lonely[m_index - m_var_info.size() - 1];
        }
    }

    inline void down() {
        if (m_index - 1 < m_var_info.size()) { // No lonely
            auto pos_last = m_bound.top();
            const auto& related = m_var_info[pos_last].related;
            version_type version;
            for (const auto& rel : related) { // Iterates on the related variables
                const auto pos = m_hash_table_position[rel];
                if (!m_var_info[pos].is_bound) {
                    const size_type next_weight =
                        predictor_type::estimate(rel, m_ptr_var_iterators->at(rel), m_ptr_ring);
                    if (next_weight != m_var_info[pos].weight) {
                        version.emplace_back(update_type{pos, m_var_info[pos].weight});
                        m_var_info[pos].weight = next_weight;
                    }
                }
            }
            m_versions.emplace(version); // Add the updates to versions
        }
    };

    inline void up() {
        if (m_index - 1 < m_var_info.size()) {                   // No lonely
            for (const update_type& update : m_versions.top()) { // Restart the weights
                m_var_info[update.pos].weight = update.w;
            }
            m_versions.pop();
        }
    };

    inline void done() {
        --m_index;
        if (m_index < m_var_info.size()) { // No lonely
            auto pos = m_bound.top();
            m_not_bound.push_back(pos); // Restart the list of unbound variables
            m_var_info[pos].is_bound = false;
            m_bound.pop();
        }
    }

    inline size_type size() {
        return m_var_info.size() + m_lonely.size();
    }

    inline size_type nolonely_size() {
        return m_var_info.size();
    }
};

}; // namespace veo
} // namespace ltj

#endif // CGD_LTJ_VEO_ADAPTIVE_HPP
