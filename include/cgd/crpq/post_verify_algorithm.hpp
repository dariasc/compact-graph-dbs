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
#include <absl/container/flat_hash_set.h>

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
    bool m_paths_connected_to_bgp = false;

    static var_type checked_variable(uint64_t variable) {
        if (variable > static_cast<uint64_t>(std::numeric_limits<var_type>::max())) {
            throw std::invalid_argument("CRPQ variable identifier does not fit the triple iterator variable type");
        }
        return static_cast<var_type>(variable);
    }

    static inline value_type get_var(const tuple_type& t, var_type v) {
        for (const auto& [var, val] : t) {
            if (var == v) return val;
        }
        return 0;
    }

    static inline bool has_var(const tuple_type& t, var_type v) {
        for (const auto& [var, val] : t) {
            if (var == v) return true;
        }
        return false;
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
            if (path.term_s.is_variable && known_vars[checked_variable(path.term_s.value)]) {
                m_paths_connected_to_bgp = true;
            }
            if (path.term_o.is_variable && known_vars[checked_variable(path.term_o.value)]) {
                m_paths_connected_to_bgp = true;
            }
            m_paths.push_back({path.term_s, path.term_o});
            m_rpq_algos.emplace_back(*m_index, std::move(path.automaton));
        }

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

        std::vector<tuple_type> current_tuples;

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

        // Stage 1: Materialize all candidate BGP tuples from Leapfrog Triejoin
        if (!m_triples.empty()) {
            struct buffer_sink {
                std::vector<tuple_type> tuples;
                void add(const tuple_type& tuple) {
                    tuples.push_back(tuple);
                }
                std::size_t size() const {
                    return tuples.size();
                }
            };

            buffer_sink bgp_results;
            // If any path is connected to BGP, it may filter or drop tuples with 0 reachable endpoints,
            // so BGP must produce candidate tuples without premature capping.
            // If paths are completely disconnected from BGP (or empty), every BGP tuple survives,
            // so BGP can safely be bounded by result_limit.
            const uint64_t bgp_limit = m_paths_connected_to_bgp ? 0 : options.result_limit;
            m_ltj->join(bgp_results, bgp_limit, timeout_seconds);

            if (context.expired()) {
                context.mark_timed_out();
                return context.status();
            }

            if (bgp_results.tuples.empty()) {
                return context.status();
            }

            current_tuples = std::move(bgp_results.tuples);
        } else {
            // No triples in query; start with 1 empty tuple to be extended/filtered by paths
            current_tuples.emplace_back();
        }

        // Stage 2: Evaluate RPQs sequentially as grouped batch operators
        for (std::size_t path_idx = 0; path_idx < m_paths.size(); ++path_idx) {
            if (current_tuples.empty() || context.expired()) {
                break;
            }

            const auto& path = m_paths[path_idx];
            const bool s_is_var = path.term_s.is_variable;
            const bool o_is_var = path.term_o.is_variable;
            const var_type s_var = s_is_var ? checked_variable(path.term_s.value) : 0;
            const var_type o_var = o_is_var ? checked_variable(path.term_o.value) : 0;

            const bool s_bound = !s_is_var || has_var(current_tuples[0], s_var);
            const bool o_bound = !o_is_var || has_var(current_tuples[0], o_var);

            if (s_bound && o_bound) {
                // Case 1: Both endpoints bound -> filter surviving candidate tuples
                std::vector<bool> survived(current_tuples.size(), false);

                if (s_is_var && o_is_var && s_var == o_var) {
                    // Repeated variable: ?x (<p>)+ ?x
                    absl::flat_hash_map<value_type, std::vector<std::size_t>> groups;
                    for (std::size_t i = 0; i < current_tuples.size(); ++i) {
                        groups[get_var(current_tuples[i], s_var)].push_back(i);
                    }
                    for (const auto& [node, row_indices] : groups) {
                        if (context.expired()) break;
                        cgd::rpq::session<index_type> sess(*m_index, m_rpq_algos[path_idx].machine(),
                                                           cgd::rpq::direction::forward, node, m_strategy);
                        if (sess.contains(node, context)) {
                            for (const auto idx : row_indices) {
                                survived[idx] = true;
                            }
                        }
                    }
                } else {
                    // Direction-adaptive grouping: group by whichever endpoint has fewer distinct
                    // candidate values to minimize the total number of BFS traversals.
                    bool group_by_s = true;
                    absl::flat_hash_map<value_type, std::vector<std::size_t>> s_groups;
                    absl::flat_hash_map<value_type, std::vector<std::size_t>> o_groups;

                    if (!s_is_var && o_is_var) {
                        group_by_s = true;
                        for (std::size_t i = 0; i < current_tuples.size(); ++i) {
                            s_groups[path.term_s.value].push_back(i);
                        }
                    } else if (s_is_var && !o_is_var) {
                        group_by_s = false;
                        for (std::size_t i = 0; i < current_tuples.size(); ++i) {
                            o_groups[path.term_o.value].push_back(i);
                        }
                    } else {
                        // Both endpoints are variables
                        for (std::size_t i = 0; i < current_tuples.size(); ++i) {
                            s_groups[get_var(current_tuples[i], s_var)].push_back(i);
                            o_groups[get_var(current_tuples[i], o_var)].push_back(i);
                        }
                        group_by_s = (s_groups.size() <= o_groups.size());
                        if (group_by_s) {
                            o_groups.clear();
                        } else {
                            s_groups.clear();
                        }
                    }

                    if (group_by_s) {
                        for (const auto& [s_val, row_indices] : s_groups) {
                            if (context.expired()) break;
                            absl::flat_hash_map<value_type, bool> group_cache;

                            if (m_reachability == cgd::rpq::reachability_mode::bidirectional) {
                                cgd::rpq::detail::bidirectional_session<index_type> bidi(
                                    *m_index, m_rpq_algos[path_idx].machine(), m_strategy);
                                for (const auto row_idx : row_indices) {
                                    if (context.expired()) break;
                                    const auto o_val = o_is_var ? get_var(current_tuples[row_idx], o_var) : path.term_o.value;
                                    auto [it, inserted] = group_cache.try_emplace(o_val, false);
                                    if (inserted) {
                                        it->second = bidi.contains(s_val, o_val, context);
                                    }
                                    if (it->second) {
                                        survived[row_idx] = true;
                                    }
                                }
                            } else {
                                cgd::rpq::session<index_type> sess(*m_index, m_rpq_algos[path_idx].machine(),
                                                                   cgd::rpq::direction::forward, s_val, m_strategy);
                                for (const auto row_idx : row_indices) {
                                    if (context.expired()) break;
                                    const auto o_val = o_is_var ? get_var(current_tuples[row_idx], o_var) : path.term_o.value;
                                    auto [it, inserted] = group_cache.try_emplace(o_val, false);
                                    if (inserted) {
                                        it->second = sess.contains(o_val, context);
                                    }
                                    if (it->second) {
                                        survived[row_idx] = true;
                                    }
                                }
                            }
                        }
                    } else {
                        // Group by o_val (backward traversal from object)
                        for (const auto& [o_val, row_indices] : o_groups) {
                            if (context.expired()) break;
                            absl::flat_hash_map<value_type, bool> group_cache;

                            if (m_reachability == cgd::rpq::reachability_mode::bidirectional) {
                                cgd::rpq::detail::bidirectional_session<index_type> bidi(
                                    *m_index, m_rpq_algos[path_idx].machine(), m_strategy);
                                for (const auto row_idx : row_indices) {
                                    if (context.expired()) break;
                                    const auto s_val = s_is_var ? get_var(current_tuples[row_idx], s_var) : path.term_s.value;
                                    auto [it, inserted] = group_cache.try_emplace(s_val, false);
                                    if (inserted) {
                                        it->second = bidi.contains(s_val, o_val, context);
                                    }
                                    if (it->second) {
                                        survived[row_idx] = true;
                                    }
                                }
                            } else {
                                cgd::rpq::session<index_type> sess(*m_index, m_rpq_algos[path_idx].machine(),
                                                                   cgd::rpq::direction::backward, o_val, m_strategy);
                                for (const auto row_idx : row_indices) {
                                    if (context.expired()) break;
                                    const auto s_val = s_is_var ? get_var(current_tuples[row_idx], s_var) : path.term_s.value;
                                    auto [it, inserted] = group_cache.try_emplace(s_val, false);
                                    if (inserted) {
                                        it->second = sess.contains(s_val, context);
                                    }
                                    if (it->second) {
                                        survived[row_idx] = true;
                                    }
                                }
                            }
                        }
                    }
                }

                if (context.expired()) {
                    break;
                }

                std::vector<tuple_type> next_tuples;
                for (std::size_t i = 0; i < current_tuples.size(); ++i) {
                    if (survived[i]) {
                        next_tuples.push_back(std::move(current_tuples[i]));
                    }
                }
                current_tuples = std::move(next_tuples);
            } else if (s_bound && !o_bound) {
                // Case 2: Subject bound, object free -> Forward generator grouped by s_val
                absl::flat_hash_map<value_type, std::vector<std::size_t>> groups;
                for (std::size_t i = 0; i < current_tuples.size(); ++i) {
                    const auto s_val = s_is_var ? get_var(current_tuples[i], s_var) : path.term_s.value;
                    groups[s_val].push_back(i);
                }

                const bool is_last_path = (path_idx == m_paths.size() - 1);
                std::vector<tuple_type> next_tuples;
                for (const auto& [s_val, row_indices] : groups) {
                    if (context.expired()) break;
                    cgd::rpq::session<index_type> sess(*m_index, m_rpq_algos[path_idx].machine(),
                                                       cgd::rpq::direction::forward, s_val, m_strategy);
                    std::vector<value_type> targets;
                    while (const auto target = sess.next(context)) {
                        targets.push_back(target);
                        if (is_last_path && options.result_limit > 0 && targets.size() >= options.result_limit) {
                            break;
                        }
                    }
                    if (context.expired()) break;
                    if (targets.empty()) {
                        continue;
                    }
                    for (const auto row_idx : row_indices) {
                        for (const auto target : targets) {
                            auto new_tuple = current_tuples[row_idx];
                            new_tuple.emplace_back(o_var, target);
                            next_tuples.push_back(std::move(new_tuple));
                            if (is_last_path && options.result_limit > 0 && next_tuples.size() >= options.result_limit) {
                                break;
                            }
                        }
                        if (is_last_path && options.result_limit > 0 && next_tuples.size() >= options.result_limit) {
                            break;
                        }
                    }
                    if (is_last_path && options.result_limit > 0 && next_tuples.size() >= options.result_limit) {
                        break;
                    }
                }
                current_tuples = std::move(next_tuples);
            } else if (!s_bound && o_bound) {
                // Case 3: Object bound, subject free -> Backward generator grouped by o_val
                absl::flat_hash_map<value_type, std::vector<std::size_t>> groups;
                for (std::size_t i = 0; i < current_tuples.size(); ++i) {
                    const auto o_val = o_is_var ? get_var(current_tuples[i], o_var) : path.term_o.value;
                    groups[o_val].push_back(i);
                }

                const bool is_last_path = (path_idx == m_paths.size() - 1);
                std::vector<tuple_type> next_tuples;
                for (const auto& [o_val, row_indices] : groups) {
                    if (context.expired()) break;
                    cgd::rpq::session<index_type> sess(*m_index, m_rpq_algos[path_idx].machine(),
                                                       cgd::rpq::direction::backward, o_val, m_strategy);
                    std::vector<value_type> sources;
                    while (const auto source = sess.next(context)) {
                        sources.push_back(source);
                        if (is_last_path && options.result_limit > 0 && sources.size() >= options.result_limit) {
                            break;
                        }
                    }
                    if (context.expired()) break;
                    if (sources.empty()) {
                        continue;
                    }
                    for (const auto row_idx : row_indices) {
                        for (const auto source : sources) {
                            auto new_tuple = current_tuples[row_idx];
                            new_tuple.emplace_back(s_var, source);
                            next_tuples.push_back(std::move(new_tuple));
                            if (is_last_path && options.result_limit > 0 && next_tuples.size() >= options.result_limit) {
                                break;
                            }
                        }
                        if (is_last_path && options.result_limit > 0 && next_tuples.size() >= options.result_limit) {
                            break;
                        }
                    }
                    if (is_last_path && options.result_limit > 0 && next_tuples.size() >= options.result_limit) {
                        break;
                    }
                }
                current_tuples = std::move(next_tuples);
            } else {
                // Case 4: Neither bound -> Full RPQ query and Cartesian product
                cgd::rpq::term left_term = s_is_var ? cgd::rpq::term::variable(s_var) : cgd::rpq::term::constant(path.term_s.value);
                cgd::rpq::term right_term = o_is_var ? cgd::rpq::term::variable(o_var) : cgd::rpq::term::constant(path.term_o.value);

                cgd::rpq::options rpq_opts;
                rpq_opts.strategy = m_strategy;
                rpq_opts.context = &context;
                if (options.deadline) {
                    const auto now = execution_options::clock_type::now();
                    if (*options.deadline <= now) {
                        context.mark_timed_out();
                        break;
                    }
                    rpq_opts.timeout_seconds = std::chrono::duration_cast<std::chrono::seconds>(*options.deadline - now).count();
                    if (rpq_opts.timeout_seconds == 0) {
                        rpq_opts.timeout_seconds = 1;
                    }
                }
                const bool is_last_path = (path_idx == m_paths.size() - 1);
                if (is_last_path && options.result_limit > 0) {
                    const uint64_t n_tuples = current_tuples.empty() ? 1 : current_tuples.size();
                    rpq_opts.result_limit = (options.result_limit + n_tuples - 1) / n_tuples;
                }

                const auto rpq_res = m_rpq_algos[path_idx].query(left_term, right_term, rpq_opts);
                if (context.expired() || rpq_res.status == cgd::rpq::completion::timed_out) {
                    context.mark_timed_out();
                    break;
                }
                if (rpq_res.pairs.empty()) {
                    current_tuples.clear();
                    break;
                }

                std::vector<tuple_type> next_tuples;
                for (const auto& tuple : current_tuples) {
                    if (context.expired()) break;
                    for (const auto& [u, v] : rpq_res.pairs) {
                        auto new_tuple = tuple;
                        if (s_is_var && o_is_var && s_var == o_var) {
                            new_tuple.emplace_back(s_var, u);
                        } else {
                            if (s_is_var) new_tuple.emplace_back(s_var, u);
                            if (o_is_var) new_tuple.emplace_back(o_var, v);
                        }
                        next_tuples.push_back(std::move(new_tuple));
                        if (is_last_path && options.result_limit > 0 && next_tuples.size() >= options.result_limit) {
                            break;
                        }
                    }
                    if (is_last_path && options.result_limit > 0 && next_tuples.size() >= options.result_limit) {
                        break;
                    }
                }
                current_tuples = std::move(next_tuples);
            }
        }

        // Stage 3: Project to query variables and emit surviving tuples
        if (context.expired()) {
            context.mark_timed_out();
            return context.status();
        }

        for (const auto& tuple : current_tuples) {
            if (context.expired()) {
                context.mark_timed_out();
                break;
            }
            if (context.should_stop(results.size())) {
                break;
            }

            tuple_type projected;
            projected.reserve(m_query_variables.size());
            for (const auto v : m_query_variables) {
                projected.emplace_back(v, get_var(tuple, v));
            }
            results.add(projected);
        }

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
