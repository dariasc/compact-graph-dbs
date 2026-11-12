#ifndef CGD_CRPQ_VEO_IRING_HPP
#define CGD_CRPQ_VEO_IRING_HPP

#include <algorithm>
#include <cstdint>
#include <functional>
#include <limits>
#include <numeric>
#include <queue>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include <absl/container/inlined_vector.h>

#include <cgd/crpq/compiled_query.hpp>
#include <cgd/crpq/detail/mixed_cursor.hpp>
#include <cgd/ring/query/traits.hpp>

namespace cgd::crpq::veo {

namespace detail {

template <class TripleIterator, uint64_t Depth = 3>
struct select_iring_trait {
    using type = std::conditional_t<
        requires(const TripleIterator& it) { it.consts(); },
        cgd::ring::util::trait_intersect<Depth>,
        cgd::ring::util::trait_intersect_unidirectional<Depth>>;
};

template <class Index, class Iterator, class Trait>
concept supports_approx_intersect = requires(Index* idx, const Iterator& it) {
    { Trait::subject(idx, it) } -> std::same_as<std::vector<uint64_t>>;
};

} // namespace detail

template <class Index, class TripleIterator, uint64_t Depth = 3>
class iring {
  public:
    using index_type = Index;
    using triple_iterator_type = TripleIterator;
    using cursor_type = cgd::crpq::detail::mixed_cursor<index_type, triple_iterator_type>;
    using var_type = typename cursor_type::var_type;
    using size_type = uint64_t;
    using cursor_id = std::size_t;
    using cursor_ids_type = absl::InlinedVector<cursor_id, 4>;
    using var_to_cursors_type = std::unordered_map<var_type, cursor_ids_type>;
    using trait_type = typename detail::select_iring_trait<triple_iterator_type, Depth>::type;

    struct info_var_type {
        var_type name;
        size_type weight;
        size_type n_patterns;
        size_type n_grounded = 0;
        std::unordered_set<var_type> related;
    };

    using pair_type = std::pair<size_type, var_type>;
    using min_heap_type = std::priority_queue<pair_type, std::vector<pair_type>, std::greater<pair_type>>;

  private:
    std::vector<var_type> m_order;
    size_type m_index_pos = 0;

    static void intersect_with(std::vector<size_type>& current, const std::vector<size_type>& candidate) {
        const size_type partitions = std::min(current.size(), candidate.size());
        for (size_type i = 0; i < partitions; ++i) {
            current[i] = std::min(current[i], candidate[i]);
        }
    }

    static size_type sum(const std::vector<size_type>& weights) {
        size_type result = 0;
        for (const size_type weight : weights) {
            result += weight;
        }
        return result;
    }

  public:
    iring() = default;

    iring(const compiled_query* plan, std::vector<cursor_type>* cursors,
          const var_to_cursors_type* var_to_cursors, index_type* index) {
        if (!plan || !cursors || !var_to_cursors) {
            return;
        }

        std::vector<info_var_type> var_info;
        std::unordered_map<var_type, size_type> hash_table_position;

        for (const auto var_id : plan->variables()) {
            const auto v = static_cast<var_type>(var_id);
            auto it = var_to_cursors->find(v);
            if (it != var_to_cursors->end()) {
                size_type grounded_cnt = 0;
                std::vector<size_type> partition_weights;
                bool has_partition_weights = false;
                size_type fallback_min_w = std::numeric_limits<size_type>::max();

                for (const auto id : it->second) {
                    const auto& pat = plan->patterns()[id];
                    if (std::holds_alternative<cgd::ltj::triple_pattern>(pat)) {
                        ++grounded_cnt;
                    } else if (const auto* path = std::get_if<compiled_path_pattern>(&pat)) {
                        if (!path->term_s.is_variable || !path->term_o.is_variable) {
                            ++grounded_cnt;
                        }
                    }

                    auto& cursor = (*cursors)[id];
                    bool handled_by_iring = false;

                    if constexpr (detail::supports_approx_intersect<index_type, triple_iterator_type, trait_type>) {
                        if (index && cursor.is_triple()) {
                            const auto* tc = cursor.as_triple();
                            const auto& tpat = tc->pattern();
                            const auto& iter = tc->iterator();

                            std::vector<size_type> weights;
                            if (tpat.s_is_variable() && tpat.term_s.value == v) {
                                weights = trait_type::subject(index, iter);
                                handled_by_iring = true;
                            } else if (tpat.p_is_variable() && tpat.term_p.value == v) {
                                weights = trait_type::predicate(index, iter);
                                handled_by_iring = true;
                            } else if (tpat.o_is_variable() && tpat.term_o.value == v) {
                                weights = trait_type::object(index, iter);
                                handled_by_iring = true;
                            }

                            if (handled_by_iring) {
                                if (!has_partition_weights) {
                                    partition_weights = std::move(weights);
                                    has_partition_weights = true;
                                } else {
                                    intersect_with(partition_weights, weights);
                                }
                            }
                        }
                    }

                    if (!handled_by_iring) {
                        fallback_min_w = std::min(fallback_min_w, cursor.weight(v));
                    }
                }

                size_type final_weight = 0;
                if (has_partition_weights) {
                    final_weight = sum(partition_weights);
                    if (fallback_min_w != std::numeric_limits<size_type>::max()) {
                        final_weight = std::min(final_weight, fallback_min_w);
                    }
                } else {
                    final_weight = (fallback_min_w == std::numeric_limits<size_type>::max()) ? 0 : fallback_min_w;
                }

                info_var_type info;
                info.name = v;
                info.weight = final_weight;
                info.n_patterns = it->second.size();
                info.n_grounded = grounded_cnt;
                info.related = {};
                var_info.push_back(std::move(info));
                hash_table_position[v] = var_info.size() - 1;
            }
        }

        const auto add_related = [&](var_type v1, var_type v2) {
            if (v1 == v2) return;
            auto it1 = hash_table_position.find(v1);
            auto it2 = hash_table_position.find(v2);
            if (it1 != hash_table_position.end() && it2 != hash_table_position.end()) {
                var_info[it1->second].related.insert(v2);
                var_info[it2->second].related.insert(v1);
            }
        };

        for (const auto& pattern : plan->patterns()) {
            if (const auto* triple = std::get_if<cgd::ltj::triple_pattern>(&pattern)) {
                if (triple->s_is_variable() && triple->p_is_variable()) {
                    add_related(static_cast<var_type>(triple->term_s.value),
                                static_cast<var_type>(triple->term_p.value));
                }
                if (triple->s_is_variable() && triple->o_is_variable()) {
                    add_related(static_cast<var_type>(triple->term_s.value),
                                static_cast<var_type>(triple->term_o.value));
                }
                if (triple->p_is_variable() && triple->o_is_variable()) {
                    add_related(static_cast<var_type>(triple->term_p.value),
                                static_cast<var_type>(triple->term_o.value));
                }
            } else if (const auto* path = std::get_if<compiled_path_pattern>(&pattern)) {
                if (path->s_is_variable() && path->o_is_variable()) {
                    add_related(static_cast<var_type>(path->term_s.value),
                                static_cast<var_type>(path->term_o.value));
                }
            }
        }

        // Sort variables: join variables (n_patterns > 1) before lonely variables (n_patterns == 1),
        // then by initial weight ascending, then by n_grounded descending.
        std::sort(var_info.begin(), var_info.end(), [](const info_var_type& l, const info_var_type& r) {
            if (l.n_patterns > 1 && r.n_patterns == 1) return true;
            if (l.n_patterns == 1 && r.n_patterns > 1) return false;
            if (l.weight != r.weight) return l.weight < r.weight;
            return l.n_grounded > r.n_grounded;
        });

        size_type lonely_start = var_info.size();
        for (size_type i = 0; i < var_info.size(); ++i) {
            hash_table_position[var_info[i].name] = i;
            if (var_info[i].n_patterns == 1 && i < lonely_start) {
                lonely_start = i;
            }
        }

        std::vector<bool> checked(var_info.size(), false);
        m_order.reserve(var_info.size());

        // Traverse connected components of join variables
        for (size_type i = 0; i < lonely_start; ++i) {
            if (!checked[i]) {
                m_order.push_back(var_info[i].name);
                checked[i] = true;
                min_heap_type heap;
                const auto fill_heap = [&](var_type v) {
                    const auto pos_var = hash_table_position[v];
                    for (const auto rel : var_info[pos_var].related) {
                        const auto pos_rel = hash_table_position[rel];
                        if (!checked[pos_rel] && var_info[pos_rel].n_patterns > 1) {
                            heap.push({var_info[pos_rel].weight, rel});
                            checked[pos_rel] = true;
                        }
                    }
                };
                fill_heap(var_info[i].name);
                while (!heap.empty()) {
                    const auto next_var = heap.top().second;
                    heap.pop();
                    m_order.push_back(next_var);
                    fill_heap(next_var);
                }
            }
        }

        // Collect lonely variables: triples first, then paths
        for (const auto& pattern : plan->patterns()) {
            if (const auto* triple = std::get_if<cgd::ltj::triple_pattern>(&pattern)) {
                const auto check_lonely = [&](const cgd::ltj::term_pattern& term) {
                    if (term.is_variable) {
                        const auto v = static_cast<var_type>(term.value);
                        auto it = var_to_cursors->find(v);
                        if (it != var_to_cursors->end() && it->second.size() == 1) {
                            if (std::find(m_order.begin(), m_order.end(), v) == m_order.end()) {
                                m_order.push_back(v);
                            }
                        }
                    }
                };
                check_lonely(triple->term_s);
                check_lonely(triple->term_p);
                check_lonely(triple->term_o);
            }
        }
        for (const auto& pattern : plan->patterns()) {
            if (const auto* path = std::get_if<compiled_path_pattern>(&pattern)) {
                const auto check_lonely = [&](const cgd::ltj::term_pattern& term) {
                    if (term.is_variable) {
                        const auto v = static_cast<var_type>(term.value);
                        auto it = var_to_cursors->find(v);
                        if (it != var_to_cursors->end() && it->second.size() == 1) {
                            if (std::find(m_order.begin(), m_order.end(), v) == m_order.end()) {
                                m_order.push_back(v);
                            }
                        }
                    }
                };
                check_lonely(path->term_s);
                check_lonely(path->term_o);
            }
        }

        m_index_pos = 0;
    }

    void rebind(std::vector<cursor_type>*, const var_to_cursors_type*) {}

    inline var_type next() {
        return m_order.at(m_index_pos++);
    }

    inline void down() {}
    inline void up() {}

    inline void done() {
        --m_index_pos;
    }

    inline size_type size() const {
        return m_order.size();
    }

    const std::vector<var_type>& order() const {
        return m_order;
    }
};

} // namespace cgd::crpq::veo

#endif // CGD_CRPQ_VEO_IRING_HPP
