/*
 * algorithm.hpp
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

#ifndef CGD_LTJ_ALGORITHM_HPP
#define CGD_LTJ_ALGORITHM_HPP

#include <cstdint>
#include <iostream>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include <cgd/ltj/join.hpp>
#include <cgd/ltj/results/results.hpp>
#include <cgd/ltj/triple_pattern.hpp>
#include <cgd/rdf/dictionary/map.hpp>
#include <cgd/rdf/parse.hpp>

namespace cgd::ltj {

template <class iterator_t, class veo_t> class algorithm {
  public:
    using value_type = uint64_t;
    using size_type = uint64_t;
    using ltj_iter_type = iterator_t;
    using var_type = typename ltj_iter_type::var_type;
    using index_scheme_type = typename ltj_iter_type::index_scheme_type;
    using const_type = typename ltj_iter_type::value_type;
    using veo_type = veo_t;
    using join_kernel_type = join_kernel<ltj_iter_type, veo_type>;
    using var_to_iterators_type = std::unordered_map<var_type, std::vector<ltj_iter_type*>>;
    using var_to_cursors_type = typename join_kernel_type::var_to_cursors_type;
    using tuple_type = typename join_kernel_type::tuple_type;
    using tuple_str_type = std::vector<std::string>;

  private:
    const std::vector<triple_pattern>* m_ptr_triple_patterns = nullptr;
    veo_type m_veo;
    index_scheme_type* m_ptr_ring = nullptr;
    std::vector<ltj_iter_type> m_iterators;
    var_to_iterators_type m_var_to_iterators;
    var_to_cursors_type m_var_to_cursors;
    bool m_is_empty = false;

    void add_var_to_iterator(var_type variable, size_type iterator_id) {
        m_var_to_iterators[variable].push_back(&m_iterators[iterator_id]);
        m_var_to_cursors[variable].push_back(iterator_id);
    }

    void register_iterator_variables(const triple_pattern& triple, size_type iterator_id) {
        if (triple.o_is_variable()) {
            add_var_to_iterator(static_cast<var_type>(triple.term_o.value), iterator_id);
        }
        if (triple.p_is_variable()) {
            add_var_to_iterator(static_cast<var_type>(triple.term_p.value), iterator_id);
        }
        if (triple.s_is_variable()) {
            add_var_to_iterator(static_cast<var_type>(triple.term_s.value), iterator_id);
        }
    }

    void rebuild_runtime_state() {
        m_var_to_iterators.clear();
        m_var_to_cursors.clear();
        if (m_is_empty || m_ptr_triple_patterns == nullptr) {
            m_veo = veo_type{};
            return;
        }
        for (size_type i = 0; i < m_iterators.size(); ++i) {
            register_iterator_variables(m_ptr_triple_patterns->at(i), i);
        }
        m_veo = veo_type(m_ptr_triple_patterns, &m_iterators, &m_var_to_iterators, m_ptr_ring);
    }

    void copy(const algorithm& other) {
        m_ptr_triple_patterns = other.m_ptr_triple_patterns;
        m_ptr_ring = other.m_ptr_ring;
        m_iterators = other.m_iterators;
        m_is_empty = other.m_is_empty;
        rebuild_runtime_state();
    }

    static bool has_repeated_variable(const triple_pattern& triple) {
        return (triple.s_is_variable() && triple.p_is_variable() && triple.term_s.value == triple.term_p.value) ||
               (triple.s_is_variable() && triple.o_is_variable() && triple.term_s.value == triple.term_o.value) ||
               (triple.p_is_variable() && triple.o_is_variable() && triple.term_p.value == triple.term_o.value);
    }

    void from_id_to_str(tuple_type& tuple, tuple_str_type& strings, const std::vector<bool>& in_predicate,
                        cgd::rdf::dictionary::basic_map& node_dictionary,
                        cgd::rdf::dictionary::basic_map& predicate_dictionary) {
        for (const auto& binding : tuple) {
            if (in_predicate[binding.first]) {
                strings[binding.first] = predicate_dictionary.extract(binding.second);
            } else {
                strings[binding.first] = node_dictionary.extract(binding.second);
            }
        }
    }

    join_kernel_type make_join_kernel() {
        return join_kernel_type(m_iterators, m_var_to_cursors, m_veo, m_is_empty);
    }

  public:
    algorithm() = default;

    algorithm(const std::vector<triple_pattern>* triple_patterns, index_scheme_type* ring)
        : m_ptr_triple_patterns(triple_patterns), m_ptr_ring(ring) {
        m_iterators.reserve(m_ptr_triple_patterns->size());
        for (size_type i = 0; i < m_ptr_triple_patterns->size(); ++i) {
            const auto& triple = m_ptr_triple_patterns->at(i);
            if (has_repeated_variable(triple)) {
                throw std::invalid_argument("Repeated variables within a triple pattern are not supported");
            }

            m_iterators.emplace_back(&triple, m_ptr_ring);
            if (m_iterators.back().is_empty()) {
                m_is_empty = true;
                return;
            }
            register_iterator_variables(triple, i);
        }
        m_veo = veo_type(m_ptr_triple_patterns, &m_iterators, &m_var_to_iterators, m_ptr_ring);
    }

    algorithm(const algorithm& other) {
        copy(other);
    }

    algorithm(algorithm&& other) {
        *this = std::move(other);
    }

    algorithm& operator=(const algorithm& other) {
        if (this != &other) {
            copy(other);
        }
        return *this;
    }

    algorithm& operator=(algorithm&& other) {
        if (this != &other) {
            m_ptr_triple_patterns = other.m_ptr_triple_patterns;
            m_ptr_ring = other.m_ptr_ring;
            m_iterators = std::move(other.m_iterators);
            m_is_empty = other.m_is_empty;
            rebuild_runtime_state();
        }
        return *this;
    }

    void swap(algorithm& other) {
        std::swap(m_ptr_triple_patterns, other.m_ptr_triple_patterns);
        std::swap(m_ptr_ring, other.m_ptr_ring);
        std::swap(m_iterators, other.m_iterators);
        std::swap(m_is_empty, other.m_is_empty);
        rebuild_runtime_state();
        other.rebuild_runtime_state();
    }

    template <class results_type>
    void join(results_type& results, size_type limit_results = 0, size_type timeout_seconds = 0) {
        auto kernel = make_join_kernel();
        kernel.join(results, limit_results, timeout_seconds);
    }

    template <class results_type>
    void join_v2(results_type& results, size_type limit_results = 0, size_type timeout_seconds = 0) {
        auto kernel = make_join_kernel();
        kernel.join_sorted(results, limit_results, timeout_seconds);
    }

    template <class results_type>
    void join_str(results_type& results, const std::vector<bool>& in_predicate,
                  cgd::rdf::dictionary::basic_map& node_dictionary,
                  cgd::rdf::dictionary::basic_map& predicate_dictionary, size_type limit_results = 0,
                  size_type timeout_seconds = 0) {
        tuple_str_type strings(m_veo.size());
        auto kernel = make_join_kernel();
        kernel.join_with(
            results,
            [&](results_type& output, tuple_type& tuple) {
                from_id_to_str(tuple, strings, in_predicate, node_dictionary, predicate_dictionary);
                output.add(strings);
            },
            limit_results, timeout_seconds);
    }

    void print_veo(std::unordered_map<uint8_t, std::string>& variable_names) {
        std::cout << "veo: ";
        for (uint64_t j = 0; j < m_veo.size(); ++j) {
            std::cout << "?" << variable_names[m_veo.next()] << " ";
        }
        std::cout << std::endl;
    }

    void print_query(std::unordered_map<uint8_t, std::string>& variable_names) {
        std::cout << "Query: " << std::endl;
        for (size_type i = 0; i < m_ptr_triple_patterns->size(); ++i) {
            m_ptr_triple_patterns->at(i).print(variable_names);
            if (i < m_ptr_triple_patterns->size() - 1) {
                std::cout << " . ";
            }
        }
        std::cout << std::endl;
    }

    void print_results(std::vector<tuple_type>& results, std::unordered_map<uint8_t, std::string>& variable_names) {
        std::cout << "Results: " << std::endl;
        uint64_t result_number = 1;
        for (tuple_type& tuple : results) {
            std::cout << "[" << result_number << "]: ";
            for (std::pair<var_type, value_type>& binding : tuple) {
                std::cout << "?" << variable_names[binding.first] << "=" << binding.second << " ";
            }
            std::cout << std::endl;
            ++result_number;
        }
    }
};

} // namespace cgd::ltj

#endif // CGD_LTJ_ALGORITHM_HPP
