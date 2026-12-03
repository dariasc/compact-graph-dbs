#ifndef CGD_CRPQ_VEO_ADAPTIVE_HPP
#define CGD_CRPQ_VEO_ADAPTIVE_HPP

#include <algorithm>
#include <limits>
#include <stack>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include <absl/container/inlined_vector.h>

#include <cgd/crpq/compiled_query.hpp>
#include <cgd/crpq/detail/mixed_cursor.hpp>

namespace cgd::crpq::veo {

template <class Index, class TripleIterator>
class adaptive {
  public:
    using index_type = Index;
    using triple_iterator_type = TripleIterator;
    using cursor_type = detail::mixed_cursor<index_type, triple_iterator_type>;
    using var_type = typename cursor_type::var_type;
    using size_type = uint64_t;
    using cursor_id = std::size_t;
    using cursor_ids_type = absl::InlinedVector<cursor_id, 4>;
    using var_to_cursors_type = std::unordered_map<var_type, cursor_ids_type>;

    struct info_var_type {
        var_type name;
        size_type weight;
        size_type pos;
        size_type n_grounded = 0;
        std::unordered_set<var_type> related;
        bool is_bound;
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

  public:
    adaptive() = default;

    adaptive(const compiled_query* plan, std::vector<cursor_type>* cursors,
             const var_to_cursors_type* var_to_cursors, index_type* index)
        : m_cursors(cursors), m_var_to_cursors(var_to_cursors), m_index(index) {
        if (!plan || !m_cursors || !m_var_to_cursors) {
            return;
        }

        // 1. Collect lonely variables (appearing in exactly 1 cursor) in pattern order:
        //    Triple-lonely variables first, then path-lonely variables.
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

        // 2. Register join variables (appearing in >= 2 cursors) in deterministic query order
        //    and compute their initial minimum weights and number of grounded patterns.
        for (const auto var_id : plan->variables()) {
            const auto v = static_cast<var_type>(var_id);
            auto it = m_var_to_cursors->find(v);
            if (it != m_var_to_cursors->end() && it->second.size() > 1) {
                size_type min_w = std::numeric_limits<size_type>::max();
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
                    min_w = std::min(min_w, (*m_cursors)[id].weight(v));
                }
                info_var_type info;
                info.name = v;
                info.weight = min_w;
                info.pos = m_var_info.size();
                info.n_grounded = grounded_cnt;
                info.is_bound = false;
                m_var_info.push_back(std::move(info));
                m_hash_table_position[v] = m_var_info.back().pos;
            }
        }

        // 3. Build hypergraph edges ('related') between join variables sharing a pattern.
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
                    size_type min_w = std::numeric_limits<size_type>::max();
                    const auto& cursor_ids = m_var_to_cursors->at(rel);
                    for (const auto id : cursor_ids) {
                        const size_type w = (*m_cursors)[id].weight(rel);
                        if (w < min_w) {
                            min_w = w;
                        }
                    }
                    if (min_w != m_var_info[pos].weight) {
                        version.push_back(update_type{pos, m_var_info[pos].weight});
                        m_var_info[pos].weight = min_w;
                    }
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

#endif // CGD_CRPQ_VEO_ADAPTIVE_HPP
