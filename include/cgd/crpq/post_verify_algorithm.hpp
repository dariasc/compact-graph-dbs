#ifndef CGD_CRPQ_POST_VERIFY_ALGORITHM_HPP
#define CGD_CRPQ_POST_VERIFY_ALGORITHM_HPP

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <stdexcept>
#include <utility>
#include <vector>

#include <absl/container/flat_hash_map.h>

#include <cgd/crpq/compiled_query.hpp>
#include <cgd/crpq/detail/triple_veo_trait.hpp>
#include <cgd/crpq/path_evaluation.hpp>
#include <cgd/crpq/query.hpp>
#include <cgd/ltj/algorithm.hpp>
#include <cgd/ltj/veo/adaptive.hpp>
#include <cgd/query/execution.hpp>
#include <cgd/rpq/algorithm.hpp>
#include <cgd/rpq/detail/bidirectional_session.hpp>
#include <cgd/rpq/session.hpp>

namespace cgd::crpq {

template <class Index, class TripleIterator,
          class VariableOrdering = cgd::ltj::veo::adaptive<TripleIterator, detail::triple_veo_trait<TripleIterator>>>
class post_verify_algorithm {
  public:
    using index_type = Index;
    using triple_iterator_type = TripleIterator;
    using var_type = typename triple_iterator_type::var_type;
    using value_type = typename triple_iterator_type::value_type;
    using size_type = uint64_t;
    using tuple_type = std::vector<std::pair<var_type, value_type>>;
    using predicate_map_type = typename compiled_query::predicate_map_type;
    using execution_options = cgd::query::execution_options;
    using completion = cgd::query::completion;
    using bgp_algorithm_type = cgd::ltj::algorithm<triple_iterator_type, VariableOrdering>;

  private:
    index_type* m_index = nullptr;
    cgd::rpq::evaluation m_strategy = cgd::rpq::evaluation::nodewise;
    cgd::rpq::reachability_mode m_reachability = cgd::rpq::reachability_mode::unidirectional;

    struct path_info {
        cgd::ltj::term_pattern term_s;
        cgd::ltj::term_pattern term_o;
    };

    std::vector<cgd::ltj::triple_pattern> m_triples;
    std::vector<path_info> m_paths;
    std::vector<cgd::rpq::algorithm<index_type>> m_rpq_algos;
    std::vector<var_type> m_query_variables;

    std::optional<bgp_algorithm_type> m_ltj;
    bool m_is_empty = false;

    // Per-path bidirectional sessions and memoization caches
    mutable std::vector<std::unique_ptr<cgd::rpq::detail::bidirectional_session<index_type>>> m_bidi_sessions;
    mutable std::vector<absl::flat_hash_map<std::pair<value_type, value_type>, bool>> m_reachability_cache;

    static var_type checked_variable(uint64_t variable) {
        if (variable > static_cast<uint64_t>(std::numeric_limits<var_type>::max())) {
            throw std::invalid_argument("CRPQ variable identifier does not fit the triple iterator variable type");
        }
        return static_cast<var_type>(variable);
    }

    bool check_reachability(std::size_t path_idx, value_type s_val, value_type o_val,
                            cgd::query::execution_context& context) const {
        const auto key = std::make_pair(s_val, o_val);
        auto it = m_reachability_cache[path_idx].find(key);
        if (it != m_reachability_cache[path_idx].end()) {
            return it->second;
        }

        bool reached = false;
        if (m_reachability == cgd::rpq::reachability_mode::bidirectional) {
            if (!m_bidi_sessions[path_idx]) {
                m_bidi_sessions[path_idx] = std::make_unique<cgd::rpq::detail::bidirectional_session<index_type>>(
                    *m_index, m_rpq_algos[path_idx].machine(), m_strategy);
            }
            reached = m_bidi_sessions[path_idx]->contains(s_val, o_val, context);
        } else {
            cgd::rpq::session<index_type> sess(*m_index, m_rpq_algos[path_idx].machine(),
                                               cgd::rpq::direction::forward, s_val, m_strategy);
            reached = sess.contains(o_val, context);
        }
        m_reachability_cache[path_idx].emplace(key, reached);
        return reached;
    }

    template <class Results>
    void execute_paths(std::size_t path_idx,
                       std::array<value_type, 256>& bindings,
                       std::array<bool, 256>& is_bound,
                       Results& results,
                       cgd::query::execution_context& context) const {
        if (context.should_stop(results.size())) {
            return;
        }

        if (path_idx == m_paths.size()) {
            tuple_type tuple;
            tuple.reserve(m_query_variables.size());
            for (const auto v : m_query_variables) {
                tuple.push_back({v, bindings[v]});
            }
            results.add(tuple);
            return;
        }

        const auto& path = m_paths[path_idx];
        const bool s_is_var = path.term_s.is_variable;
        const bool o_is_var = path.term_o.is_variable;

        const value_type s_val = s_is_var ? bindings[path.term_s.value] : path.term_s.value;
        const bool s_bound = !s_is_var || is_bound[path.term_s.value];

        const value_type o_val = o_is_var ? bindings[path.term_o.value] : path.term_o.value;
        const bool o_bound = !o_is_var || is_bound[path.term_o.value];

        // Case 1: Both endpoints bound -> Boolean reachability check
        if (s_bound && o_bound) {
            if (s_is_var && o_is_var && path.term_s.value == path.term_o.value) {
                // Repeated variable: ?x (<p>)* ?x
                cgd::rpq::session<index_type> sess(*m_index, m_rpq_algos[path_idx].machine(),
                                                   cgd::rpq::direction::forward, s_val, m_strategy);
                if (sess.contains(s_val, context)) {
                    execute_paths(path_idx + 1, bindings, is_bound, results, context);
                }
            } else {
                if (check_reachability(path_idx, s_val, o_val, context)) {
                    execute_paths(path_idx + 1, bindings, is_bound, results, context);
                }
            }
            return;
        }

        // Case 2: Subject bound, object free -> Forward traversal
        if (s_bound && !o_bound) {
            const auto obj_var = static_cast<var_type>(path.term_o.value);
            cgd::rpq::session<index_type> sess(*m_index, m_rpq_algos[path_idx].machine(),
                                               cgd::rpq::direction::forward, s_val, m_strategy);
            for (auto node = sess.next(context); node != 0; node = sess.next(context)) {
                if (context.should_stop(results.size())) {
                    return;
                }
                bindings[obj_var] = node;
                is_bound[obj_var] = true;
                execute_paths(path_idx + 1, bindings, is_bound, results, context);
                is_bound[obj_var] = false;
            }
            return;
        }

        // Case 3: Object bound, subject free -> Backward traversal
        if (!s_bound && o_bound) {
            const auto subj_var = static_cast<var_type>(path.term_s.value);
            cgd::rpq::session<index_type> sess(*m_index, m_rpq_algos[path_idx].machine(),
                                               cgd::rpq::direction::backward, o_val, m_strategy);
            for (auto node = sess.next(context); node != 0; node = sess.next(context)) {
                if (context.should_stop(results.size())) {
                    return;
                }
                bindings[subj_var] = node;
                is_bound[subj_var] = true;
                execute_paths(path_idx + 1, bindings, is_bound, results, context);
                is_bound[subj_var] = false;
            }
            return;
        }

        // Case 4: Neither bound -> Full RPQ query
        cgd::rpq::options opts;
        opts.strategy = m_strategy;
        opts.context = &context;
        const auto left_term = s_is_var ? cgd::rpq::term::variable(path.term_s.value)
                                         : cgd::rpq::term::constant(path.term_s.value);
        const auto right_term = o_is_var ? cgd::rpq::term::variable(path.term_o.value)
                                          : cgd::rpq::term::constant(path.term_o.value);
        auto res = m_rpq_algos[path_idx].query(left_term, right_term, opts);

        const auto subj_var = static_cast<var_type>(path.term_s.value);
        const auto obj_var = static_cast<var_type>(path.term_o.value);

        for (const auto& [u, v] : res.pairs) {
            if (context.should_stop(results.size())) {
                return;
            }
            if (s_is_var) {
                bindings[subj_var] = u;
                is_bound[subj_var] = true;
            }
            if (o_is_var) {
                bindings[obj_var] = v;
                is_bound[obj_var] = true;
            }
            execute_paths(path_idx + 1, bindings, is_bound, results, context);
            if (s_is_var) {
                is_bound[subj_var] = false;
            }
            if (o_is_var) {
                is_bound[obj_var] = false;
            }
        }
    }

    void build(compiled_query&& plan) {
        std::vector<compiled_path_pattern> raw_paths;
        for (auto& pat : plan.patterns()) {
            if (auto* triple = std::get_if<cgd::ltj::triple_pattern>(&pat)) {
                m_triples.push_back(*triple);
            } else {
                raw_paths.push_back(std::move(std::get<compiled_path_pattern>(pat)));
            }
        }

        m_query_variables.reserve(plan.variables().size());
        for (const auto v : plan.variables()) {
            m_query_variables.push_back(checked_variable(v));
        }

        // Separate and check ground paths (constant -> constant) upfront
        std::vector<compiled_path_pattern> non_ground_paths;
        cgd::query::execution_context ctx;
        for (auto& path : raw_paths) {
            if (!path.term_s.is_variable && !path.term_o.is_variable) {
                bool reached = false;
                if (m_reachability == cgd::rpq::reachability_mode::bidirectional) {
                    cgd::rpq::detail::bidirectional_session<index_type> bidi(*m_index, path.automaton, m_strategy);
                    reached = bidi.contains(path.term_s.value, path.term_o.value, ctx);
                } else {
                    cgd::rpq::session<index_type> sess(*m_index, path.automaton,
                                                       cgd::rpq::direction::forward, path.term_s.value, m_strategy);
                    reached = sess.contains(path.term_o.value, ctx);
                }
                if (!reached) {
                    m_is_empty = true;
                    return;
                }
            } else {
                non_ground_paths.push_back(std::move(path));
            }
        }

        // Order paths: pure filters first (both endpoints in BGP or constants), then generators
        std::vector<bool> known_vars(256, false);
        for (const auto& triple : m_triples) {
            if (triple.term_s.is_variable) known_vars[checked_variable(triple.term_s.value)] = true;
            if (triple.term_p.is_variable) known_vars[checked_variable(triple.term_p.value)] = true;
            if (triple.term_o.is_variable) known_vars[checked_variable(triple.term_o.value)] = true;
        }

        std::vector<compiled_path_pattern> ordered_paths;
        std::vector<bool> path_used(non_ground_paths.size(), false);

        while (ordered_paths.size() < non_ground_paths.size()) {
            int best_idx = -1;
            int best_priority = 999;
            for (std::size_t i = 0; i < non_ground_paths.size(); ++i) {
                if (path_used[i]) continue;
                const bool s_known = !non_ground_paths[i].term_s.is_variable || known_vars[checked_variable(non_ground_paths[i].term_s.value)];
                const bool o_known = !non_ground_paths[i].term_o.is_variable || known_vars[checked_variable(non_ground_paths[i].term_o.value)];
                int prio = 2; // neither known
                if (s_known && o_known) prio = 0; // pure filter
                else if (s_known || o_known) prio = 1; // generator

                if (prio < best_priority) {
                    best_priority = prio;
                    best_idx = static_cast<int>(i);
                    if (prio == 0) break;
                }
            }

            if (best_idx >= 0) {
                path_used[best_idx] = true;
                if (non_ground_paths[best_idx].term_s.is_variable) known_vars[checked_variable(non_ground_paths[best_idx].term_s.value)] = true;
                if (non_ground_paths[best_idx].term_o.is_variable) known_vars[checked_variable(non_ground_paths[best_idx].term_o.value)] = true;
                ordered_paths.push_back(std::move(non_ground_paths[best_idx]));
            } else {
                break;
            }
        }

        m_paths.reserve(ordered_paths.size());
        m_rpq_algos.reserve(ordered_paths.size());
        for (auto& path : ordered_paths) {
            m_paths.push_back({path.term_s, path.term_o});
            m_rpq_algos.emplace_back(*m_index, std::move(path.automaton));
        }

        m_bidi_sessions.resize(m_paths.size());
        m_reachability_cache.resize(m_paths.size());

        if (!m_triples.empty()) {
            m_ltj.emplace(&m_triples, m_index);
            // If any triple iterator was empty, ltj will produce 0 results
        }
    }

    template <class Results>
    completion execute(Results& results, execution_options options) {
        cgd::query::execution_context context(std::move(options));
        if (m_is_empty) {
            return context.status();
        }

        if (m_triples.empty()) {
            std::array<value_type, 256> bindings{};
            std::array<bool, 256> is_bound{};
            execute_paths(0, bindings, is_bound, results, context);
            return context.status();
        }

        struct proxy_sink {
            const post_verify_algorithm* self;
            Results& results;
            cgd::query::execution_context& context;

            void add(const tuple_type& bgp_tuple) {
                std::array<value_type, 256> bindings{};
                std::array<bool, 256> is_bound{};
                for (const auto& [var, val] : bgp_tuple) {
                    bindings[var] = val;
                    is_bound[var] = true;
                }
                self->execute_paths(0, bindings, is_bound, results, context);
            }

            std::size_t size() const {
                return results.size();
            }
        };

        proxy_sink sink{this, results, context};
        uint64_t timeout_seconds = 0;
        if (options.deadline) {
            const auto now = execution_options::clock_type::now();
            if (*options.deadline <= now) {
                context.mark_timed_out();
                return context.status();
            }
            timeout_seconds = std::chrono::duration_cast<std::chrono::seconds>(*options.deadline - now).count();
            if (timeout_seconds == 0) {
                timeout_seconds = 1;
            }
        }
        m_ltj->join(sink, options.result_limit, timeout_seconds);
        context.should_stop(results.size());
        return context.status();
    }

  public:
    post_verify_algorithm(const query& source, index_type& index, const predicate_map_type& predicates,
                          cgd::rpq::evaluation rpq_evaluation = cgd::rpq::evaluation::nodewise,
                          cgd::rpq::reachability_mode reachability = cgd::rpq::reachability_mode::unidirectional)
        : m_index(&index), m_strategy(rpq_evaluation), m_reachability(reachability) {
        compiled_query plan(source, predicates, cgd::rpq::detail::index_predicate_count(index));
        build(std::move(plan));
    }

    post_verify_algorithm(compiled_query&& plan, index_type& index,
                          cgd::rpq::evaluation rpq_evaluation = cgd::rpq::evaluation::nodewise,
                          cgd::rpq::reachability_mode reachability = cgd::rpq::reachability_mode::unidirectional)
        : m_index(&index), m_strategy(rpq_evaluation), m_reachability(reachability) {
        build(std::move(plan));
    }

    post_verify_algorithm(const query& source, index_type& index, const predicate_map_type& predicates,
                          path_evaluation,
                          cgd::rpq::evaluation rpq_evaluation = cgd::rpq::evaluation::nodewise,
                          cgd::rpq::reachability_mode reachability = cgd::rpq::reachability_mode::unidirectional)
        : post_verify_algorithm(source, index, predicates, rpq_evaluation, reachability) {}

    post_verify_algorithm(compiled_query&& plan, index_type& index, path_evaluation,
                          cgd::rpq::evaluation rpq_evaluation = cgd::rpq::evaluation::nodewise,
                          cgd::rpq::reachability_mode reachability = cgd::rpq::reachability_mode::unidirectional)
        : post_verify_algorithm(std::move(plan), index, rpq_evaluation, reachability) {}

    post_verify_algorithm(const post_verify_algorithm&) = delete;
    post_verify_algorithm& operator=(const post_verify_algorithm&) = delete;

    post_verify_algorithm(post_verify_algorithm&& other) noexcept = default;
    post_verify_algorithm& operator=(post_verify_algorithm&& other) noexcept = default;

    template <class Results>
    completion join(Results& results, size_type limit_results = 0, size_type timeout_seconds = 0) {
        return execute(results, execution_options::with_timeout(limit_results, timeout_seconds));
    }

    template <class Results>
    completion join(Results& results, execution_options options) {
        return execute(results, std::move(options));
    }

    template <class Results>
    completion join_sorted(Results& results, size_type limit_results = 0, size_type timeout_seconds = 0) {
        return join(results, limit_results, timeout_seconds);
    }
};

} // namespace cgd::crpq

#endif // CGD_CRPQ_POST_VERIFY_ALGORITHM_HPP
