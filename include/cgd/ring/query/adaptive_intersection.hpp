#ifndef CGD_RING_QUERY_ADAPTIVE_INTERSECTION_HPP
#define CGD_RING_QUERY_ADAPTIVE_INTERSECTION_HPP

#include <algorithm>
#include <cstdint>
#include <list>
#include <stack>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include <cgd/ring/query/traits.hpp>
#include <cgd/rdf/types.hpp>
#include <cgd/ltj/triple_pattern.hpp>

namespace cgd::ring {
namespace veo {

// Adaptive VEO using the refined wavelet-tree intersection estimator from
// IRing. Weights are recomputed after every binding on the current LTJ branch.
template <class Iterator, class Trait = util::trait_intersect<3>> class adaptive_intersection {
  public:
    using iterator_type = Iterator;
    using variable_type = typename iterator_type::var_type;
    using size_type = uint64_t;
    using index_type = typename iterator_type::index_scheme_type;
    using trait_type = Trait;
    using var_to_iterators_type = std::unordered_map<variable_type, std::vector<iterator_type*>>;

  private:
    struct variable_info {
        variable_type name{};
        size_type weight = 0;
        size_type position = 0;
        std::vector<size_type> partition_weights;
        std::unordered_set<variable_type> related;
        bool is_bound = false;
    };

    struct weight_update {
        size_type position = 0;
        size_type previous_weight = 0;
    };

    using version_type = std::vector<weight_update>;

    const var_to_iterators_type* m_ptr_var_iterators = nullptr;
    index_type* m_ptr_index = nullptr;
    std::unordered_map<variable_type, size_type> m_positions;
    std::vector<variable_info> m_variables;
    std::vector<variable_type> m_lonely;
    size_type m_index = 0;
    std::list<size_type> m_not_bound;
    std::stack<size_type> m_bound;
    std::stack<version_type> m_versions;

    static size_type sum(const std::vector<size_type>& weights) {
        size_type result = 0;
        for (const size_type weight : weights) {
            result += weight;
        }
        return result;
    }

    static void intersect_with(std::vector<size_type>& current, const std::vector<size_type>& candidate) {
        const size_type partitions = std::min(current.size(), candidate.size());
        for (size_type i = 0; i < partitions; ++i) {
            current[i] = std::min(current[i], candidate[i]);
        }
    }

    bool add_variable(variable_type variable, size_type iterator_index, cgd::rdf::state_type component,
                      const std::vector<iterator_type>* iterators) {
        if (m_ptr_var_iterators->at(variable).size() == 1) {
            m_lonely.emplace_back(variable);
            return false;
        }

        auto weights = trait_type::get(m_ptr_index, iterators->at(iterator_index), component);
        const auto found = m_positions.find(variable);
        if (found == m_positions.end()) {
            variable_info info;
            info.name = variable;
            info.partition_weights = std::move(weights);
            info.weight = sum(info.partition_weights);
            info.position = m_variables.size();
            m_positions.emplace(variable, info.position);
            m_not_bound.push_back(info.position);
            m_variables.emplace_back(std::move(info));
        } else {
            variable_info& info = m_variables[found->second];
            intersect_with(info.partition_weights, weights);
            info.weight = sum(info.partition_weights);
        }
        return true;
    }

    void add_relation(variable_type variable, variable_type related) {
        m_variables[m_positions.at(variable)].related.insert(related);
        m_variables[m_positions.at(related)].related.insert(variable);
    }

    std::vector<size_type> estimate(variable_type variable) const {
        const auto& iterators = m_ptr_var_iterators->at(variable);
        std::vector<size_type> result;
        for (iterator_type* iterator : iterators) {
            std::vector<size_type> candidate;
            if (iterator->is_variable_subject(variable)) {
                candidate = trait_type::subject(m_ptr_index, *iterator);
            } else if (iterator->is_variable_predicate(variable)) {
                candidate = trait_type::predicate(m_ptr_index, *iterator);
            } else {
                candidate = trait_type::object(m_ptr_index, *iterator);
            }

            if (result.empty()) {
                result = std::move(candidate);
            } else {
                intersect_with(result, candidate);
            }
        }
        return result;
    }

  public:
    adaptive_intersection() = default;

    adaptive_intersection(const std::vector<cgd::ltj::triple_pattern>* triple_patterns,
                              const std::vector<iterator_type>* iterators, const var_to_iterators_type* var_iterators,
                              index_type* index)
        : m_ptr_var_iterators(var_iterators), m_ptr_index(index) {
        for (size_type i = 0; i < triple_patterns->size(); ++i) {
            const cgd::ltj::triple_pattern& pattern = triple_patterns->at(i);
            bool has_subject = false;
            bool has_predicate = false;
            bool has_object = false;
            variable_type subject{};
            variable_type predicate{};
            variable_type object{};

            if (pattern.s_is_variable()) {
                subject = static_cast<variable_type>(pattern.term_s.value);
                has_subject = add_variable(subject, i, cgd::rdf::s, iterators);
            }
            if (pattern.p_is_variable()) {
                predicate = static_cast<variable_type>(pattern.term_p.value);
                has_predicate = add_variable(predicate, i, cgd::rdf::p, iterators);
            }
            if (pattern.o_is_variable()) {
                object = static_cast<variable_type>(pattern.term_o.value);
                has_object = add_variable(object, i, cgd::rdf::o, iterators);
            }

            if (has_subject && has_predicate) {
                add_relation(subject, predicate);
            }
            if (has_subject && has_object) {
                add_relation(subject, object);
            }
            if (has_predicate && has_object) {
                add_relation(predicate, object);
            }
        }
    }

    variable_type next() {
        if (m_index < m_variables.size()) {
            auto minimum = m_not_bound.begin();
            for (auto candidate = m_not_bound.begin(); candidate != m_not_bound.end(); ++candidate) {
                if (m_variables[*candidate].weight < m_variables[*minimum].weight) {
                    minimum = candidate;
                }
            }

            const size_type position = *minimum;
            m_variables[position].is_bound = true;
            m_bound.push(position);
            m_not_bound.erase(minimum);
            ++m_index;
            return m_variables[position].name;
        }

        const size_type lonely_position = m_index - m_variables.size();
        ++m_index;
        return m_lonely[lonely_position];
    }

    void down() {
        if (m_index - 1 >= m_variables.size()) {
            return;
        }

        version_type version;
        if (m_not_bound.size() <= 1) {
            m_versions.push(std::move(version));
            return;
        }

        const size_type last_position = m_bound.top();
        for (const variable_type related : m_variables[last_position].related) {
            const size_type position = m_positions.at(related);
            if (m_variables[position].is_bound) {
                continue;
            }

            const auto weights = estimate(related);
            version.push_back({position, m_variables[position].weight});
            m_variables[position].weight = sum(weights);
        }
        m_versions.push(std::move(version));
    }

    void up() {
        if (m_index - 1 >= m_variables.size()) {
            return;
        }

        for (const weight_update& update : m_versions.top()) {
            m_variables[update.position].weight = update.previous_weight;
        }
        m_versions.pop();
    }

    void done() {
        --m_index;
        if (m_index >= m_variables.size()) {
            return;
        }

        const size_type position = m_bound.top();
        m_bound.pop();
        m_variables[position].is_bound = false;
        m_not_bound.push_back(position);
    }

    size_type size() const {
        return m_variables.size() + m_lonely.size();
    }

    size_type nolonely_size() const {
        return m_variables.size();
    }
};

} // namespace veo
} // namespace ring

#endif // CGD_RING_QUERY_ADAPTIVE_INTERSECTION_HPP
