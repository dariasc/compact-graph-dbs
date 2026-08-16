/*
 * ltj_algorithm.hpp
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

#ifndef LTJ_ALGORITHM_HPP
#define LTJ_ALGORITHM_HPP

#include <triple_pattern.hpp>
#include <dict/dict_map.hpp>
#include <query/ltj_iterator_basic.hpp>
#include <query/ltj_iterator_lite.hpp>
#include <query/ltj_iterator_dyn.hpp>
#include <query/ltj_iterator_metatrie.hpp>
#include <query/ltj_iterator_metatrie_dyn.hpp>
#include <veo/veo_simple.hpp>
#include <veo/veo_adaptive.hpp>
#include <results/results.hpp>
#include <util/rdf_util.hpp>
#include <chrono>
#include <iostream>
#include <stdexcept>
#include <unordered_map>
#include <utility>
#include <vector>

#define EXPT_TIME_SOL 0

namespace ltj {

template <class iterator_t = ltj_iterator_lite<cltj::compact_ltj, uint8_t, uint64_t>,
          class veo_t = veo::veo_adaptive<iterator_t, util::trait_size>>
class ltj_algorithm {

  public:
    typedef uint64_t value_type;
    typedef uint64_t size_type;
    typedef iterator_t ltj_iter_type;
    typedef typename ltj_iter_type::var_type var_type;
    typedef typename ltj_iter_type::index_scheme_type index_scheme_type;
    typedef typename ltj_iter_type::value_type const_type;
    typedef veo_t veo_type;
    typedef std::unordered_map<var_type, std::vector<ltj_iter_type*>> var_to_iterators_type;
    typedef std::vector<std::pair<var_type, const_type>> tuple_type;
    typedef std::vector<std::string> tuple_str_type;
    typedef std::chrono::high_resolution_clock::time_point time_point_type;
    // typedef ::util::results_collector<tuple_type> results_type;

  private:
    const std::vector<triple_pattern>* m_ptr_triple_patterns;
    veo_type m_veo;
    index_scheme_type* m_ptr_ring;
    std::vector<ltj_iter_type> m_iterators;
    var_to_iterators_type m_var_to_iterators;
    bool m_is_empty = false;

    void copy(const ltj_algorithm& o) {
        m_ptr_triple_patterns = o.m_ptr_triple_patterns;
        m_veo = o.m_veo;
        m_ptr_ring = o.m_ptr_ring;
        m_iterators = o.m_iterators;
        m_var_to_iterators = o.m_var_to_iterators;
        m_is_empty = o.m_is_empty;
    }

    inline void add_var_to_iterator(const var_type var, ltj_iter_type* ptr_iterator) {
        auto it = m_var_to_iterators.find(var);
        if (it != m_var_to_iterators.end()) {
            it->second.push_back(ptr_iterator);
        } else {
            std::vector<ltj_iter_type*> vec = {ptr_iterator};
            m_var_to_iterators.insert({var, vec});
        }
    }

    static bool has_repeated_variable(const triple_pattern& triple) {
        return (triple.s_is_variable() && triple.p_is_variable() &&
                triple.term_s.value == triple.term_p.value) ||
               (triple.s_is_variable() && triple.o_is_variable() &&
                triple.term_s.value == triple.term_o.value) ||
               (triple.p_is_variable() && triple.o_is_variable() &&
                triple.term_p.value == triple.term_o.value);
    }

    void from_id_to_str(tuple_type& t, tuple_str_type& t_str, const std::vector<bool>& in_p, dict::basic_map& dict_so,
                        dict::basic_map& dict_p) {
        for (auto& p : t) {
            if (in_p[p.first]) {
                t_str[p.first] = dict_p.extract(p.second);
            } else {
                t_str[p.first] = dict_so.extract(p.second);
            }
        }
    }

  public:
    ltj_algorithm() = default;

    ltj_algorithm(const std::vector<triple_pattern>* triple_patterns, index_scheme_type* ring) {
        m_ptr_triple_patterns = triple_patterns;
        m_ptr_ring = ring;

        size_type i = 0;
        m_iterators.reserve(m_ptr_triple_patterns->size());
        for (const auto& triple : *m_ptr_triple_patterns) {
            if (has_repeated_variable(triple)) {
                throw std::invalid_argument("Repeated variables within a triple pattern are not supported");
            }

            // Bulding iterators
            m_iterators.emplace_back(ltj_iter_type(&triple, m_ptr_ring));
            if (m_iterators[i].is_empty()) {
                m_is_empty = true;
                return;
            }

            // For each variable we add the pointers to its iterators
            if (triple.o_is_variable()) {
                add_var_to_iterator(triple.term_o.value, &(m_iterators[i]));
            }
            if (triple.p_is_variable()) {
                add_var_to_iterator(triple.term_p.value, &(m_iterators[i]));
            }
            if (triple.s_is_variable()) {
                add_var_to_iterator(triple.term_s.value, &(m_iterators[i]));
            }
            ++i;
        }

        m_veo = veo_type(m_ptr_triple_patterns, &m_iterators, &m_var_to_iterators, m_ptr_ring);
    }

    ltj_algorithm(const ltj_algorithm& o) {
        copy(o);
    }

    ltj_algorithm(ltj_algorithm&& o) {
        *this = std::move(o);
    }

    ltj_algorithm& operator=(const ltj_algorithm& o) {
        if (this != &o) {
            copy(o);
        }
        return *this;
    }

    ltj_algorithm& operator=(ltj_algorithm&& o) {
        if (this != &o) {
            m_ptr_triple_patterns = std::move(o.m_ptr_triple_patterns);
            m_veo = std::move(o.m_veo);
            m_ptr_ring = std::move(o.m_ptr_ring);
            m_iterators = std::move(o.m_iterators);
            m_var_to_iterators = std::move(o.m_var_to_iterators);
            m_is_empty = o.m_is_empty;
        }
        return *this;
    }

    void swap(ltj_algorithm& o) {
        std::swap(m_ptr_triple_patterns, o.m_ptr_triple_patterns);
        std::swap(m_veo, o.m_veo);
        std::swap(m_ptr_ring, o.m_ptr_ring);
        std::swap(m_iterators, o.m_iterators);
        std::swap(m_var_to_iterators, o.m_var_to_iterators);
        std::swap(m_is_empty, o.m_is_empty);
    }

    /**
     *
     * @param res               Results
     * @param limit_results     Limit of results
     * @param timeout_seconds   Timeout in seconds
     */
    template <class results_type>
    void join(/*vector<tuple_type> &res,*/
              results_type& res, const size_type limit_results = 0, const size_type timeout_seconds = 0) {
        if (m_is_empty)
            return;
        time_point_type start = std::chrono::high_resolution_clock::now();
        tuple_type t(m_veo.size());
        search(0, t, res, start, limit_results, timeout_seconds);
    };

    template <class results_type>
    void join_v2(/*vector<tuple_type> &res,*/
                 results_type& res, const size_type limit_results = 0, const size_type timeout_seconds = 0) {
        if (m_is_empty)
            return;
        time_point_type start = std::chrono::high_resolution_clock::now();
        tuple_type t(m_veo.size());
        search_v2(0, t, res, start, limit_results, timeout_seconds);
    };

    /**
     *
     * @param res               Results
     * @param limit_results     Limit of results
     * @param timeout_seconds   Timeout in seconds
     */
    template <class results_type>
    void join_str(/*vector<tuple_type> &res,*/
                  results_type& res, const std::vector<bool>& in_p, dict::basic_map& dict_so, dict::basic_map& dict_p,
                  const size_type limit_results = 0, const size_type timeout_seconds = 0) {
        if (m_is_empty)
            return;
        time_point_type start = std::chrono::high_resolution_clock::now();
        tuple_type t(m_veo.size());
        tuple_str_type t_str(m_veo.size());
        search_str(0, t, t_str, res, in_p, dict_so, dict_p, start, limit_results, timeout_seconds);
    };

    /**
     *
     * @param j                 Index of the variable
     * @param tuple             Tuple of the current search
     * @param res               Results
     * @param start             Initial time to check timeout
     * @param limit_results     Limit of results
     * @param timeout_seconds   Timeout in seconds
     */
    template <class results_type>
    bool search_str(const size_type j, tuple_type& tuple, tuple_str_type& t_str, results_type& res,
                    const std::vector<bool>& in_p, dict::basic_map& dict_so, dict::basic_map& dict_p,
                    const time_point_type start, const size_type limit_results = 0,
                    const size_type timeout_seconds = 0) {
        //(Optional) Check timeout
        if (timeout_seconds > 0) {
            time_point_type stop = std::chrono::high_resolution_clock::now();
            auto sec = std::chrono::duration_cast<std::chrono::seconds>(stop - start).count();
            if (sec > timeout_seconds) {
                return false;
            }
        }

        //(Optional) Check limit
        if (limit_results > 0 && res.size() == limit_results) {
            return false;
        }

        if (j == m_veo.size()) {
            // Report results
            // res.emplace_back(tuple);
            from_id_to_str(tuple, t_str, in_p, dict_so, dict_p);
            res.add(t_str);
        } else {
            var_type x_j = m_veo.next();
            std::vector<ltj_iter_type*>& itrs = m_var_to_iterators[x_j];
            bool ok;
            if (itrs.size() == 1 && itrs[0]->in_last_level()) { // Lonely variables
                auto results = itrs[0]->seek_all(x_j);
                for (const auto& c : results) {
                    // 1. Adding result to tuple
                    tuple[j] = {x_j, c};
                    // 2. Going down in the trie by setting x_j = c (\mu(t_i) in paper)
                    itrs[0]->down(x_j, c);
                    m_veo.down();
                    // 2. Search with the next variable x_{j+1}
                    ok = search_str(j + 1, tuple, t_str, res, in_p, dict_so, dict_p, start, limit_results,
                                    timeout_seconds);
                    if (!ok)
                        return false;
                    // 4. Going up in the trie by removing x_j = c
                    itrs[0]->up(x_j);
                    m_veo.up();
                }
            } else {
                value_type c = seek(x_j);
                while (c != 0) { // If empty c=0
                    // 1. Adding result to tuple
                    tuple[j] = {x_j, c};
                    // 2. Going down in the tries by setting x_j = c (\mu(t_i) in paper)
                    for (ltj_iter_type* iter : itrs) {
                        iter->down(x_j, c);
                    }
                    m_veo.down();
                    // 3. Search with the next variable x_{j+1}
                    ok = search_str(j + 1, tuple, t_str, res, in_p, dict_so, dict_p, start, limit_results,
                                    timeout_seconds);
                    if (!ok)
                        return false;
                    // 4. Going up in the tries by removing x_j = c
                    for (ltj_iter_type* iter : itrs) {
                        iter->up(x_j);
                    }
                    m_veo.up();
                    // 5. Next constant for x_j
                    c = seek(x_j, c + 1);
                }
            }
            m_veo.done();
        }
        return true;
    };

    /**
     *
     * @param j                 Index of the variable
     * @param tuple             Tuple of the current search
     * @param res               Results
     * @param start             Initial time to check timeout
     * @param limit_results     Limit of results
     * @param timeout_seconds   Timeout in seconds
     */
    template <class results_type>
    bool search(const size_type j, tuple_type& tuple, results_type& res, const time_point_type start,
                const size_type limit_results = 0, const size_type timeout_seconds = 0) {
        //(Optional) Check timeout
        if (timeout_seconds > 0) {
            time_point_type stop = std::chrono::high_resolution_clock::now();
            auto sec = std::chrono::duration_cast<std::chrono::seconds>(stop - start).count();
            if (sec > timeout_seconds) {
                return false;
            }
        }

        //(Optional) Check limit
        if (limit_results > 0 && res.size() == limit_results) {
            return false;
        }

        if (j == m_veo.size()) {
            // Report results
            // res.emplace_back(tuple);
            res.add(tuple);
#if EXPT_TIME_SOL
            if (res.size() % 1000 == 0) {
                time_point_type stop = std::chrono::high_resolution_clock::now();
                auto sec = std::chrono::duration_cast<std::chrono::seconds>(stop - start).count();
                std::cerr << res.size() << ";" << sec << std::endl;
            }
#endif
            /*cout << "Add result" << endl;
            for(const auto &dat : tuple){
                cout << "{" << (uint64_t) dat.first << "=" << dat.second << "} ";
            }
            cout << endl;*/
        } else {
            var_type x_j = m_veo.next();
            std::vector<ltj_iter_type*>& itrs = m_var_to_iterators[x_j];
            bool ok;
            if (itrs.size() == 1 && itrs[0]->in_last_level()) { // Lonely variables
                auto results = itrs[0]->seek_all(x_j);
                for (const auto& c : results) {
                    // 1. Adding result to tuple
                    tuple[j] = {x_j, c};
                    // 2. Going down in the trie by setting x_j = c (\mu(t_i) in paper)
                    itrs[0]->down(x_j, c);
                    m_veo.down();
                    // 2. Search with the next variable x_{j+1}
                    ok = search(j + 1, tuple, res, start, limit_results, timeout_seconds);
                    if (!ok)
                        return false;
                    // 4. Going up in the trie by removing x_j = c
                    itrs[0]->up(x_j);
                    m_veo.up();
                }
            } else {
                value_type c = seek(x_j);
                while (c != 0) { // If empty c=0
                    // 1. Adding result to tuple
                    tuple[j] = {x_j, c};
                    // 2. Going down in the tries by setting x_j = c (\mu(t_i) in paper)
                    for (ltj_iter_type* iter : itrs) {
                        iter->down(x_j, c);
                    }
                    m_veo.down();
                    // 3. Search with the next variable x_{j+1}
                    ok = search(j + 1, tuple, res, start, limit_results, timeout_seconds);
                    if (!ok)
                        return false;
                    // 4. Going up in the tries by removing x_j = c
                    for (ltj_iter_type* iter : itrs) {
                        iter->up(x_j);
                    }
                    m_veo.up();
                    // 5. Next constant for x_j
                    c = seek(x_j, c + 1);
                }
            }
            m_veo.done();
        }
        return true;
    };

    static bool compare_iterator(ltj_iter_type* iter1, ltj_iter_type* iter2) {
        return iter1->interval_length() < iter2->interval_length();
    }

    /**
     *
     * @param j                 Index of the variable
     * @param tuple             Tuple of the current search
     * @param res               Results
     * @param start             Initial time to check timeout
     * @param limit_results     Limit of results
     * @param timeout_seconds   Timeout in seconds
     */
    template <class results_type>
    bool search_v2(const size_type j, tuple_type& tuple, results_type& res, const time_point_type start,
                   const size_type limit_results = 0, const size_type timeout_seconds = 0) {
        //(Optional) Check timeout
        if (timeout_seconds > 0) {
            time_point_type stop = std::chrono::high_resolution_clock::now();
            auto sec = std::chrono::duration_cast<std::chrono::seconds>(stop - start).count();
            if (sec > timeout_seconds) {
                return false;
            }
        }

        //(Optional) Check limit
        if (limit_results > 0 && res.size() == limit_results) {
            return false;
        }

        if (j == m_veo.size()) {
            // Report results
            // res.emplace_back(tuple);
            res.add(tuple);
#if EXPT_TIME_SOL
            if (res.size() % 1000 == 0) {
                time_point_type stop = std::chrono::high_resolution_clock::now();
                auto sec = std::chrono::duration_cast<std::chrono::seconds>(stop - start).count();
                std::cerr << res.size() << ";" << sec << std::endl;
            }
#endif
            /*cout << "Add result" << endl;
            for(const auto &dat : tuple){
                cout << "{" << (uint64_t) dat.first << "=" << dat.second << "} ";
            }
            cout << endl;*/
        } else {
            var_type x_j = m_veo.next();
            std::vector<ltj_iter_type*>& itrs = m_var_to_iterators[x_j];
            bool ok;
            if (itrs.size() == 1 && itrs[0]->in_last_level()) { // Lonely variables
                auto results = itrs[0]->seek_all(x_j);
                for (const auto& c : results) {
                    // 1. Adding result to tuple
                    tuple[j] = {x_j, c};
                    // 2. Going down in the trie by setting x_j = c (\mu(t_i) in paper)
                    itrs[0]->down(x_j, c);
                    m_veo.down();
                    // 2. Search with the next variable x_{j+1}
                    ok = search_v2(j + 1, tuple, res, start, limit_results, timeout_seconds);
                    if (!ok)
                        return false;
                    // 4. Going up in the trie by removing x_j = c
                    itrs[0]->up(x_j);
                    m_veo.up();
                }
            } else {
                std::vector<ltj_iter_type*> sorted_itrs = itrs; // copy iterators to sort them by interval length
                std::sort(sorted_itrs.begin(), sorted_itrs.end(), [x_j](ltj_iter_type* iter1, ltj_iter_type* iter2) {
                    return iter1->interval_length(x_j) < iter2->interval_length(x_j);
                });
                value_type c = seek(sorted_itrs, x_j);
                while (c != 0) { // If empty c=0
                    // 1. Adding result to tuple
                    tuple[j] = {x_j, c};
                    // 2. Going down in the tries by setting x_j = c (\mu(t_i) in paper)
                    for (ltj_iter_type* iter : sorted_itrs) {
                        iter->down(x_j, c);
                    }
                    m_veo.down();
                    // 3. Search with the next variable x_{j+1}
                    ok = search_v2(j + 1, tuple, res, start, limit_results, timeout_seconds);
                    if (!ok)
                        return false;
                    // 4. Going up in the tries by removing x_j = c
                    for (ltj_iter_type* iter : sorted_itrs) {
                        iter->up(x_j);
                    }
                    m_veo.up();
                    // 5. Next constant for x_j
                    c = seek(sorted_itrs, x_j, c + 1);
                }
            }
            m_veo.done();
        }
        return true;
    };

    /**
     *
     * @param x_j   Variable
     * @param c     Constant. If it is unknown the value is -1
     * @return      The next constant that matches the intersection between the triples of x_j.
     *              If the intersection is empty, it returns 0.
     */

    value_type seek(const var_type x_j, value_type c = -1) {
        std::vector<ltj_iter_type*>& itrs = m_var_to_iterators[x_j];
        value_type c_i, c_prev = 0, i = 0, n_ok = 0;
        while (true) {
            // Compute leap for each triple that contains x_j
            if (c == -1) {
                c_i = itrs[i]->leap(x_j);
            } else {
                c_i = itrs[i]->leap(x_j, c);
            }
            if (c_i == 0) {
                for (auto& itr : itrs) {
                    itr->leap_done();
                }
                return 0; // Empty intersection
            }
            n_ok = (c_i == c_prev) ? n_ok + 1 : 1;
            if (n_ok == itrs.size())
                return c_i;
            c = c_prev = c_i;
            i = (i + 1 == itrs.size()) ? 0 : i + 1;
        }
    }

    /*value_type seek(std::vector<ltj_iter_type*>& itrs, const var_type x_j, value_type c=-1) {
        value_type c_i = 0, i = 0;
        while (i < itrs.size()){
            //Compute leap for each triple that contains x_j
            c_i = (c == -1) ? itrs[i]->leap(x_j) : itrs[i]->leap(x_j, c);
            if(c_i == 0) {
                for(auto &itr : itrs){
                    itr->leap_done();
                }
                return 0; //Empty intersection
            }
            i = (i == 0 || c_i == c) ? i + 1 : 0;
            c = c_i;
        }
        return c_i;
    }*/

    /**
     * Seek avoiding recomputing the iterators that have already matched
     */
    value_type seek(std::vector<ltj_iter_type*>& itrs, const var_type x_j, value_type c = -1) {
        value_type c_i = (c == -1) ? itrs[0]->leap(x_j) : itrs[0]->leap(x_j, c);
        if (c_i == 0) {
            for (auto& itr : itrs) {
                itr->leap_done();
            }
            return 0;
        }
        c = c_i;
        size_type i = 1, match = 0;
        while (i < itrs.size()) {
            if (i == match) {
                ++i;
                continue;
            }
            c_i = itrs[i]->leap(x_j, c);
            if (c_i == 0) {
                for (auto& itr : itrs) {
                    itr->leap_done();
                }
                return 0;
            }
            if (c_i == c) {
                ++i;
            } else {
                match = i;
                i = 0;
            }
            c = c_i;
        }
        return c_i;
    }

    void print_veo(std::unordered_map<uint8_t, std::string>& ht) {
        std::cout << "veo: ";
        for (uint64_t j = 0; j < m_veo.size(); ++j) {
            std::cout << "?" << ht[m_veo.next()] << " ";
        }
        std::cout << std::endl;
    }

    void print_query(std::unordered_map<uint8_t, std::string>& ht) {
        std::cout << "Query: " << std::endl;
        for (size_type i = 0; i < m_ptr_triple_patterns->size(); ++i) {
            m_ptr_triple_patterns->at(i).print(ht);
            if (i < m_ptr_triple_patterns->size() - 1) {
                std::cout << " . ";
            }
        }
        std::cout << std::endl;
    }

    void print_results(std::vector<tuple_type>& res, std::unordered_map<uint8_t, std::string>& ht) {
        std::cout << "Results: " << std::endl;
        uint64_t i = 1;
        for (tuple_type& tuple : res) {
            std::cout << "[" << i << "]: ";
            for (std::pair<var_type, value_type>& pair : tuple) {
                std::cout << "?" << ht[pair.first] << "=" << pair.second << " ";
            }
            std::cout << std::endl;
            ++i;
        }
    }
};
} // namespace ltj

#endif // LTJ_ALGORITHM_HPP
