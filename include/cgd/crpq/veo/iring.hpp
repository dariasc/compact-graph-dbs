#ifndef CGD_CRPQ_VEO_IRING_HPP
#define CGD_CRPQ_VEO_IRING_HPP

#include <algorithm>
#include <cstdint>
#include <functional>
#include <limits>
#include <numeric>
#include <queue>
#include <stack>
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

template <class Index, class Iterator>
concept supports_approx_intersect = requires(Index* idx, const Iterator& it) {
    { it.interval() };
    { idx->ai_bwd_S(uint64_t{1}, it.interval()) } -> std::same_as<std::vector<uint64_t>>;
};

inline void intersect_partitions(std::vector<uint64_t>& current, const std::vector<uint64_t>& candidate) {
    const uint64_t partitions = std::min(current.size(), candidate.size());
    for (uint64_t i = 0; i < partitions; ++i) {
        current[i] = std::min(current[i], candidate[i]);
    }
}

inline uint64_t sum_partitions(const std::vector<uint64_t>& weights) {
    uint64_t result = 0;
    for (const uint64_t weight : weights) {
        result += weight;
    }
    return result;
}

template <class Index, class TripleIterator, class Trait, class VarType, class Cursors, class VarToCursors>
uint64_t estimate_variable_weight(
    VarType v,
    Index* index,
    Cursors& cursors,
    const VarToCursors& var_to_cursors) {
    auto it = var_to_cursors.find(v);
    if (it == var_to_cursors.end()) {
        return 0;
    }

    std::vector<uint64_t> partition_weights;
    bool has_partition_weights = false;
    uint64_t fallback_min_w = std::numeric_limits<uint64_t>::max();

    for (const auto id : it->second) {
        auto& cursor = cursors[id];
        bool handled_by_iring = false;

        if constexpr (supports_approx_intersect<Index, TripleIterator>) {
            if (index && cursor.is_triple()) {
                const auto* tc = cursor.as_triple();
                const auto& tpat = tc->pattern();
                const auto& iter = tc->iterator();

                std::vector<uint64_t> weights;
                if (tpat.s_is_variable() && tpat.term_s.value == v) {
                    weights = Trait::subject(index, iter);
                    handled_by_iring = true;
                } else if (tpat.p_is_variable() && tpat.term_p.value == v) {
                    weights = Trait::predicate(index, iter);
                    handled_by_iring = true;
                } else if (tpat.o_is_variable() && tpat.term_o.value == v) {
                    weights = Trait::object(index, iter);
                    handled_by_iring = true;
                }

                if (handled_by_iring) {
                    if (!has_partition_weights) {
                        partition_weights = std::move(weights);
                        has_partition_weights = true;
                    } else {
                        intersect_partitions(partition_weights, weights);
                    }
                }
            }
        }

        if (!handled_by_iring) {
            fallback_min_w = std::min(fallback_min_w, cursor.weight(v));
        }
    }

    uint64_t final_weight = 0;
    if (has_partition_weights) {
        final_weight = sum_partitions(partition_weights);
        if (fallback_min_w != std::numeric_limits<uint64_t>::max()) {
            final_weight = std::min(final_weight, fallback_min_w);
        }
    } else {
        final_weight = (fallback_min_w == std::numeric_limits<uint64_t>::max()) ? 0 : fallback_min_w;
    }
    return final_weight;
}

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
                for (const auto id : it->second) {
                    const auto& pat = plan->patterns()[id];
                    if (std::holds_alternative<cgd::ltj::triple_pattern>(pat)) {
                        ++grounded_cnt;
                    } else if (const auto* path = std::get_if<compiled_path_pattern>(&pat)) {
                        if (!path->term_s.is_variable || !path->term_o.is_variable) {
                            ++grounded_cnt;
                        }
                    }
                }

                const size_type final_weight =
                    detail::estimate_variable_weight<index_type, triple_iterator_type, trait_type>(
                        v, index, *cursors, *var_to_cursors);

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

template <class Index, class TripleIterator, uint64_t Depth = 3>
class iring_adaptive {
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
        size_type pos;
        size_type n_grounded = 0;
        std::unordered_set<var_type> related;
        bool is_bound = false;
    };

    struct update_type {
        size_type pos;
        size_type w;
    };

    using version_type = std::vector<update_type>;
    using versions_type = std::stack<version_type>;
    using bound_type = std::stack<size_type>;

  private:
    std::vector<cursor_type>* m_cursors = nullptr;
    const var_to_cursors_type* m_var_to_cursors = nullptr;
    index_type* m_index = nullptr;
    std::unordered_map<var_type, size_type> m_hash_table_position;
    std::vector<info_var_type> m_var_info;
    std::vector<var_type> m_lonely;
    size_type m_index_pos = 0;
    bound_type m_bound;
    versions_type m_versions;

    size_type estimate_weight(var_type v) const {
        return detail::estimate_variable_weight<index_type, triple_iterator_type, trait_type>(
            v, m_index, *m_cursors, *m_var_to_cursors);
    }

  public:
    iring_adaptive() = default;

    iring_adaptive(const compiled_query* plan, std::vector<cursor_type>* cursors,
                   const var_to_cursors_type* var_to_cursors, index_type* index)
        : m_cursors(cursors), m_var_to_cursors(var_to_cursors), m_index(index) {
        if (!plan || !m_cursors || !m_var_to_cursors) {
            return;
        }

        // 1. Collect lonely variables: triples first, then paths
        for (const auto& pattern : plan->patterns()) {
            if (const auto* triple = std::get_if<cgd::ltj::triple_pattern>(&pattern)) {
                const auto check_lonely = [&](const cgd::ltj::term_pattern& term) {
                    if (term.is_variable) {
                        const auto v = static_cast<var_type>(term.value);
                        auto it = m_var_to_cursors->find(v);
                        if (it != m_var_to_cursors->end() && it->second.size() == 1) {
                            if (std::find(m_lonely.begin(), m_lonely.end(), v) == m_lonely.end()) {
                                m_lonely.push_back(v);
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
                        auto it = m_var_to_cursors->find(v);
                        if (it != m_var_to_cursors->end() && it->second.size() == 1) {
                            if (std::find(m_lonely.begin(), m_lonely.end(), v) == m_lonely.end()) {
                                m_lonely.push_back(v);
                            }
                        }
                    }
                };
                check_lonely(path->term_s);
                check_lonely(path->term_o);
            }
        }

        // 2. Register join variables and compute initial IRing weights
        for (const auto var_id : plan->variables()) {
            const auto v = static_cast<var_type>(var_id);
            auto it = m_var_to_cursors->find(v);
            if (it != m_var_to_cursors->end() && it->second.size() > 1) {
                size_type grounded_cnt = 0;
                for (const auto id : it->second) {
                    const auto& pat = plan->patterns()[id];
                    if (std::holds_alternative<cgd::ltj::triple_pattern>(pat)) {
                        ++grounded_cnt;
                    } else if (const auto* path = std::get_if<compiled_path_pattern>(&pat)) {
                        if (!path->term_s.is_variable || !path->term_o.is_variable) {
                            ++grounded_cnt;
                        }
                    }
                }

                const size_type weight =
                    detail::estimate_variable_weight<index_type, triple_iterator_type, trait_type>(
                        v, m_index, *m_cursors, *m_var_to_cursors);

                info_var_type info;
                info.name = v;
                info.weight = weight;
                info.pos = m_var_info.size();
                info.n_grounded = grounded_cnt;
                info.is_bound = false;
                m_var_info.push_back(std::move(info));
                m_hash_table_position[v] = m_var_info.back().pos;
            }
        }

        // 3. Build related graph
        const auto add_related = [&](var_type v1, var_type v2) {
            if (v1 == v2) return;
            auto it1 = m_hash_table_position.find(v1);
            auto it2 = m_hash_table_position.find(v2);
            if (it1 != m_hash_table_position.end() && it2 != m_hash_table_position.end()) {
                m_var_info[it1->second].related.insert(v2);
                m_var_info[it2->second].related.insert(v1);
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

        m_index_pos = 0;
    }

    void rebind(std::vector<cursor_type>* cursors, const var_to_cursors_type* var_to_cursors) {
        m_cursors = cursors;
        m_var_to_cursors = var_to_cursors;
    }

    inline bool is_connected_to_bound(const info_var_type& v) const {
        for (const auto rel : v.related) {
            const auto pos = m_hash_table_position.at(rel);
            if (m_var_info[pos].is_bound) {
                return true;
            }
        }
        return false;
    }

    inline var_type next() {
        if (m_index_pos < m_var_info.size()) {
            const bool has_bound = !m_bound.empty();
            bool best_connected = false;
            bool best_grounded = false;
            size_type min_weight = std::numeric_limits<size_type>::max();
            size_type max_grounded = 0;
            size_type min_pos = m_var_info.size();
            for (size_type pos = 0; pos < m_var_info.size(); ++pos) {
                const auto& v = m_var_info[pos];
                if (v.is_bound) {
                    continue;
                }
                const bool connected = has_bound && is_connected_to_bound(v);
                const bool grounded = v.n_grounded > 0;
                if (min_pos == m_var_info.size() ||
                    (connected && !best_connected) ||
                    (connected == best_connected &&
                     ((grounded && !best_grounded) ||
                      (grounded == best_grounded &&
                       (v.weight < min_weight ||
                        (v.weight == min_weight && v.n_grounded > max_grounded)))))) {
                    best_connected = connected;
                    best_grounded = grounded;
                    min_weight = v.weight;
                    max_grounded = v.n_grounded;
                    min_pos = pos;
                }
            }
            m_var_info[min_pos].is_bound = true;
            m_bound.push(min_pos);
            ++m_index_pos;
            return m_var_info[min_pos].name;
        } else {
            const size_type lonely_idx = m_index_pos - m_var_info.size();
            ++m_index_pos;
            return m_lonely[lonely_idx];
        }
    }

    inline void down() {
        if (m_index_pos + 1 < m_var_info.size()) {
            version_type version;
            const auto pos_last = m_bound.top();
            const auto& related = m_var_info[pos_last].related;
            for (const auto& rel : related) {
                const auto pos = m_hash_table_position.at(rel);
                if (!m_var_info[pos].is_bound) {
                    const size_type new_w = estimate_weight(rel);
                    version.push_back(update_type{pos, m_var_info[pos].weight});
                    m_var_info[pos].weight = new_w;
                }
            }
            m_versions.push(std::move(version));
        }
    }

    inline void up() {
        if (m_index_pos + 1 < m_var_info.size()) {
            if (!m_versions.empty()) {
                for (const auto& update : m_versions.top()) {
                    m_var_info[update.pos].weight = update.w;
                }
                m_versions.pop();
            }
        }
    }

    inline void done() {
        --m_index_pos;
        if (m_index_pos < m_var_info.size()) {
            const auto pos = m_bound.top();
            m_bound.pop();
            m_var_info[pos].is_bound = false;
        }
    }

    inline size_type size() const {
        return m_var_info.size() + m_lonely.size();
    }

    inline size_type nolonely_size() const {
        return m_var_info.size();
    }
};

} // namespace cgd::crpq::veo

#endif // CGD_CRPQ_VEO_IRING_HPP
