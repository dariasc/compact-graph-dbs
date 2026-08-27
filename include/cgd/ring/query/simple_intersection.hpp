#ifndef CGD_RING_QUERY_SIMPLE_INTERSECTION_HPP
#define CGD_RING_QUERY_SIMPLE_INTERSECTION_HPP

#include <algorithm>
#include <cstdint>
#include <functional>
#include <queue>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include <cgd/ring/query/traits.hpp>
#include <cgd/rdf/types.hpp>
#include <cgd/ltj/triple_pattern.hpp>

namespace cgd::ring {
namespace veo {

// Global VEO using the refined wavelet-tree intersection estimator from the
// IRing variants. Unlike the scalar LTJ traits, the estimator returns one
// weight per alphabet partition and combines them component-wise.
template <class Iterator, class Trait = util::trait_intersect<3>> class simple_intersection {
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
        size_type triple_count = 0;
        std::vector<size_type> partition_weights;
        std::unordered_set<variable_type> related;
    };

    using weighted_variable = std::pair<size_type, variable_type>;
    using min_heap_type =
        std::priority_queue<weighted_variable, std::vector<weighted_variable>, std::greater<weighted_variable>>;

    std::vector<variable_type> m_order;
    size_type m_index = 0;
    size_type m_nolonely_size = 0;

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

    static void add_relation(variable_type variable, variable_type related,
                             std::unordered_map<variable_type, size_type>& positions,
                             std::vector<variable_info>& variables) {
        variables[positions.at(variable)].related.insert(related);
        variables[positions.at(related)].related.insert(variable);
    }

    static void add_related(variable_type variable, const std::unordered_map<variable_type, size_type>& positions,
                            const std::vector<variable_info>& variables, std::vector<bool>& checked,
                            min_heap_type& heap) {
        const auto position = positions.at(variable);
        for (const variable_type related : variables[position].related) {
            const auto related_position = positions.at(related);
            if (!checked[related_position] && variables[related_position].triple_count > 1) {
                heap.push({variables[related_position].weight, related});
                checked[related_position] = true;
            }
        }
    }

    struct variable_less {
        bool operator()(const variable_info& lhs, const variable_info& rhs) const {
            if (lhs.triple_count > 1 && rhs.triple_count == 1) {
                return true;
            }
            if (lhs.triple_count == 1 && rhs.triple_count > 1) {
                return false;
            }
            return lhs.weight < rhs.weight;
        }
    };

  public:
    simple_intersection() = default;

    simple_intersection(const std::vector<cgd::ltj::triple_pattern>* triple_patterns,
                            const std::vector<iterator_type>* iterators, const var_to_iterators_type*,
                            index_type* index) {
        std::vector<variable_info> variables;
        std::unordered_map<variable_type, size_type> positions;

        auto add_variable = [&](variable_type variable, size_type iterator_index, cgd::rdf::state_type component) {
            auto weights = trait_type::get(index, iterators->at(iterator_index), component);
            const auto found = positions.find(variable);
            if (found == positions.end()) {
                variable_info info;
                info.name = variable;
                info.partition_weights = std::move(weights);
                info.weight = sum(info.partition_weights);
                info.triple_count = 1;
                positions.emplace(variable, variables.size());
                variables.emplace_back(std::move(info));
            } else {
                variable_info& info = variables[found->second];
                ++info.triple_count;
                intersect_with(info.partition_weights, weights);
                info.weight = sum(info.partition_weights);
            }
        };

        for (size_type i = 0; i < triple_patterns->size(); ++i) {
            const cgd::ltj::triple_pattern& pattern = triple_patterns->at(i);
            bool has_subject = false;
            bool has_predicate = false;
            bool has_object = false;
            variable_type subject{};
            variable_type predicate{};
            variable_type object{};

            if (pattern.s_is_variable()) {
                has_subject = true;
                subject = static_cast<variable_type>(pattern.term_s.value);
                add_variable(subject, i, cgd::rdf::s);
            }
            if (pattern.p_is_variable()) {
                has_predicate = true;
                predicate = static_cast<variable_type>(pattern.term_p.value);
                add_variable(predicate, i, cgd::rdf::p);
            }
            if (pattern.o_is_variable()) {
                has_object = true;
                object = static_cast<variable_type>(pattern.term_o.value);
                add_variable(object, i, cgd::rdf::o);
            }

            if (has_subject && has_predicate) {
                add_relation(subject, predicate, positions, variables);
            }
            if (has_subject && has_object) {
                add_relation(subject, object, positions, variables);
            }
            if (has_predicate && has_object) {
                add_relation(predicate, object, positions, variables);
            }
        }

        std::sort(variables.begin(), variables.end(), variable_less{});
        size_type lonely_start = variables.size();
        for (size_type i = 0; i < variables.size(); ++i) {
            positions[variables[i].name] = i;
            if (variables[i].triple_count == 1 && lonely_start == variables.size()) {
                lonely_start = i;
            }
        }
        m_nolonely_size = lonely_start;

        std::vector<bool> checked(variables.size(), false);
        m_order.reserve(variables.size());
        for (size_type i = 0; i < lonely_start; ++i) {
            if (checked[i]) {
                continue;
            }
            variable_type variable = variables[i].name;
            m_order.push_back(variable);
            checked[i] = true;

            min_heap_type heap;
            add_related(variable, positions, variables, checked, heap);
            while (!heap.empty()) {
                variable = heap.top().second;
                heap.pop();
                m_order.push_back(variable);
                add_related(variable, positions, variables, checked, heap);
            }
        }
        for (size_type i = lonely_start; i < variables.size(); ++i) {
            m_order.push_back(variables[i].name);
        }
    }

    variable_type next() {
        return m_order[m_index++];
    }

    void down() {}

    void up() {}

    void done() {
        --m_index;
    }

    size_type size() const {
        return m_order.size();
    }

    size_type nolonely_size() const {
        return m_nolonely_size;
    }
};

} // namespace veo
} // namespace ring

#endif // CGD_RING_QUERY_SIMPLE_INTERSECTION_HPP
