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

#ifndef CGD_LTJ_VEO_SIMPLE_HPP
#define CGD_LTJ_VEO_SIMPLE_HPP

#include <cgd/ltj/predictor.hpp>
#include <cgd/ltj/triple_pattern.hpp>
#include <cgd/ltj/traits.hpp>
#include <algorithm>
#include <functional>
#include <queue>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace cgd::ltj {

namespace veo {

template <class ltj_iterator_t, class veo_trait_t = util::trait_size>
class simple {
  public:
    typedef ltj_iterator_t ltj_iter_type;
    typedef typename ltj_iter_type::var_type var_type;
    typedef uint64_t size_type;
    typedef typename ltj_iter_type::index_scheme_type index_scheme_type;
    typedef struct {
        var_type name;
        size_type weight;
        size_type fwd_steps;
        size_type n_triples;
        std::unordered_set<var_type> related;
    } info_var_type;

    typedef std::tuple<size_type, size_type, var_type> heap_entry_type;
    typedef veo_trait_t veo_trait_type;
    using predictor_type = detail::resolve_predictor_t<veo_trait_t, var_type, ltj_iter_type, index_scheme_type>;
    typedef std::priority_queue<heap_entry_type, std::vector<heap_entry_type>, std::greater<heap_entry_type>>
        min_heap_type;
    typedef std::unordered_map<var_type, std::vector<ltj_iter_type*>> var_to_iterators_type;

  private:
    const std::vector<triple_pattern>* m_ptr_triple_patterns = nullptr;
    const std::vector<ltj_iter_type>* m_ptr_iterators = nullptr;
    index_scheme_type* m_ptr_ring = nullptr;
    std::vector<var_type> m_order;
    size_type m_index = 0;
    size_type m_nolonely_size = 0;

    void var_to_vector(const var_type var, const var_to_iterators_type* var_iterators,
                       std::unordered_map<var_type, size_type>& hash_table, std::vector<info_var_type>& vec) {
        auto it = hash_table.find(var);
        if (it == hash_table.end()) {
            info_var_type info;
            info.name = var;
            info.weight = predictor_type::estimate(var, var_iterators->at(var), m_ptr_ring);
            info.fwd_steps = 0;
            if constexpr (requires(const ltj_iter_type& it_ref, var_type v) { it_ref.is_backward_compatible(v); }) {
                for (const auto* it_ptr : var_iterators->at(var)) {
                    if (!it_ptr->is_backward_compatible(var)) ++info.fwd_steps;
                }
            }
            info.n_triples = 1;
            vec.emplace_back(info);
            hash_table.insert({var, vec.size() - 1});
        } else {
            ++vec[it->second].n_triples;
        }
    }

    void var_to_related(const var_type var, const var_type rel, std::unordered_map<var_type, size_type>& hash_table,
                        std::vector<info_var_type>& vec) {
        auto pos_var = hash_table[var];
        vec[pos_var].related.insert(rel);
        auto pos_rel = hash_table[rel];
        vec[pos_rel].related.insert(var);
    }

    void fill_heap(const var_type var, std::unordered_map<var_type, size_type>& hash_table,
                   std::vector<info_var_type>& vec, std::vector<bool>& checked, min_heap_type& heap) {
        auto pos_var = hash_table[var];
        for (const auto& e : vec[pos_var].related) {
            auto pos_rel = hash_table[e];
            if (!checked[pos_rel] && vec[pos_rel].n_triples > 1) {
                heap.push({vec[pos_rel].weight, vec[pos_rel].fwd_steps, e});
                checked[pos_rel] = true;
            }
        }
    }

    struct compare_var_info {
        inline bool operator()(const info_var_type& linfo, const info_var_type& rinfo) {
            if (linfo.n_triples > 1 && rinfo.n_triples == 1) {
                return true;
            }
            if (linfo.n_triples == 1 && rinfo.n_triples > 1) {
                return false;
            }
            if (linfo.weight != rinfo.weight) {
                return linfo.weight < rinfo.weight;
            }
            return linfo.fwd_steps < rinfo.fwd_steps;
        }
    };

  public:
    simple() = default;

    simple(const std::vector<triple_pattern>* triple_patterns, const std::vector<ltj_iter_type>* iterators,
               const var_to_iterators_type* var_iterators, index_scheme_type* r) {
        m_ptr_triple_patterns = triple_patterns;
        m_ptr_iterators = iterators;
        m_ptr_ring = r;

        // 1. Filling var_info with data about each variable
        std::vector<info_var_type> var_info;
        std::unordered_map<var_type, size_type> hash_table_position;
        size_type i = 0;
        for (const triple_pattern& triple_pattern : *m_ptr_triple_patterns) {
            bool s = false, p = false, o = false;
            var_type var_s{}, var_p{}, var_o{};
            if (triple_pattern.s_is_variable()) {
                s = true;
                var_s = (var_type)triple_pattern.term_s.value;
                var_to_vector(var_s, var_iterators, hash_table_position, var_info);
            }
            if (triple_pattern.p_is_variable()) {
                p = true;
                var_p = (var_type)triple_pattern.term_p.value;
                var_to_vector(var_p, var_iterators, hash_table_position, var_info);
            }
            if (triple_pattern.o_is_variable()) {
                o = true;
                var_o = (var_type)triple_pattern.term_o.value;
                var_to_vector(var_o, var_iterators, hash_table_position, var_info);
            }

            if (s && p) {
                var_to_related(var_s, var_p, hash_table_position, var_info);
            }
            if (s && o) {
                var_to_related(var_s, var_o, hash_table_position, var_info);
            }
            if (p && o) {
                var_to_related(var_p, var_o, hash_table_position, var_info);
            }
            ++i;
        }

        // 2. Sorting variables according to their weights.
        std::sort(var_info.begin(), var_info.end(), compare_var_info());
        size_type lonely_start = var_info.size();
        for (i = 0; i < var_info.size(); ++i) {
            hash_table_position[var_info[i].name] = i;
            if (var_info[i].n_triples == 1 && i < lonely_start) {
                lonely_start = i;
            }
        }
        m_nolonely_size = i;
        // 3. Choosing the variables
        i = 0;
        std::vector<bool> checked(var_info.size(), false);
        m_order.reserve(var_info.size());
        while (i < lonely_start) { // Related variables
            if (!checked[i]) {
                m_order.push_back(var_info[i].name); // Adding var to gao
                checked[i] = true;
                min_heap_type heap; // Stores the related variables that are related with the chosen ones
                auto var_name = var_info[i].name;
                fill_heap(var_name, hash_table_position, var_info, checked, heap);
                while (!heap.empty()) {
                    var_name = std::get<2>(heap.top());
                    heap.pop();
                    m_order.push_back(var_name);
                    fill_heap(var_name, hash_table_position, var_info, checked, heap);
                }
            }
            ++i;
        }
        while (i < var_info.size()) {            // Lonely variables
            m_order.push_back(var_info[i].name); // Adding var to gao
            ++i;
        }
        m_index = 0;
    }

    void swap(simple& o) {
        std::swap(m_ptr_triple_patterns, o.m_ptr_triple_patterns);
        std::swap(m_ptr_iterators, o.m_ptr_iterators);
        std::swap(m_ptr_ring, o.m_ptr_ring);
        std::swap(m_order, o.m_order);
        std::swap(m_index, o.m_index);
        std::swap(m_nolonely_size, o.m_nolonely_size);
    }

    inline var_type next() {
        ++m_index;
        return m_order[m_index - 1];
    }

    inline void down() {};

    inline void up() {};

    inline void done() {
        --m_index;
    };

    inline size_type size() {
        return m_order.size();
    }

    inline size_type nolonely_size() {
        return m_nolonely_size;
    }
};

}; // namespace veo
} // namespace ltj

#endif // CGD_LTJ_VEO_SIMPLE_HPP
