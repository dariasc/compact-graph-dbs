#ifndef CGD_CRPQ_COMPILED_QUERY_HPP
#define CGD_CRPQ_COMPILED_QUERY_HPP

#include <cstdint>
#include <stdexcept>
#include <utility>
#include <variant>
#include <vector>

#include <cgd/crpq/query.hpp>
#include <cgd/rpq/automaton.hpp>

namespace cgd::crpq {

struct compiled_path_pattern {
    cgd::ltj::term_pattern term_s;
    cgd::ltj::term_pattern term_o;
    cgd::rpq::automaton automaton;

    compiled_path_pattern(cgd::ltj::term_pattern subject, cgd::ltj::term_pattern object,
                          cgd::rpq::automaton path_automaton)
        : term_s(subject), term_o(object), automaton(std::move(path_automaton)) {}

    compiled_path_pattern(compiled_path_pattern&&) noexcept = default;
    compiled_path_pattern& operator=(compiled_path_pattern&&) noexcept = default;

    compiled_path_pattern(const compiled_path_pattern&) = delete;
    compiled_path_pattern& operator=(const compiled_path_pattern&) = delete;

    bool s_is_variable() const {
        return term_s.is_variable;
    }

    bool o_is_variable() const {
        return term_o.is_variable;
    }
};

using compiled_pattern = std::variant<cgd::ltj::triple_pattern, compiled_path_pattern>;

class compiled_query {
  public:
    using predicate_map_type = cgd::rpq::automaton::predicate_map_type;

  private:
    std::vector<compiled_pattern> m_patterns;
    std::vector<uint64_t> m_variables;

    void register_variable(const cgd::ltj::term_pattern& term);
    void append_triple(cgd::ltj::triple_pattern triple);
    void append_path(const path_pattern& path, const predicate_map_type& predicates, std::size_t predicate_count = 0);

  public:
    compiled_query(const query& source, const predicate_map_type& predicates, std::size_t predicate_count = 0);

    compiled_query(compiled_query&&) noexcept = default;
    compiled_query& operator=(compiled_query&&) noexcept = default;

    compiled_query(const compiled_query&) = delete;
    compiled_query& operator=(const compiled_query&) = delete;

    const std::vector<uint64_t>& variables() const {
        return m_variables;
    }

    const std::vector<compiled_pattern>& patterns() const {
        return m_patterns;
    }

    std::vector<compiled_pattern>& patterns() {
        return m_patterns;
    }
};

inline void compiled_query::register_variable(const cgd::ltj::term_pattern& term) {
    if (!term.is_variable) {
        return;
    }
    for (const auto variable : m_variables) {
        if (variable == term.value) {
            return;
        }
    }
    m_variables.push_back(term.value);
}

inline void compiled_query::append_triple(cgd::ltj::triple_pattern triple) {
    const auto same_variable = [](const cgd::ltj::term_pattern& left, const cgd::ltj::term_pattern& right) {
        return left.is_variable && right.is_variable && left.value == right.value;
    };
    // TODO: Support equality constraints between positions in LTJ cursors and
    // remove this rejection.
    if (same_variable(triple.term_s, triple.term_p) || same_variable(triple.term_s, triple.term_o) ||
        same_variable(triple.term_p, triple.term_o)) {
        throw std::invalid_argument("Repeated variables within a triple pattern are not supported");
    }
    register_variable(triple.term_s);
    register_variable(triple.term_p);
    register_variable(triple.term_o);
    m_patterns.emplace_back(std::move(triple));
}

inline void compiled_query::append_path(const path_pattern& path, const predicate_map_type& predicates,
                                        std::size_t predicate_count) {
    cgd::rpq::automaton automaton(path.expression, predicates, predicate_count);
    const bool repeated_endpoints =
        path.term_s.is_variable && path.term_o.is_variable && path.term_s.value == path.term_o.value;
    if (automaton.kind() == cgd::rpq::automaton::expression_kind::single_label && !repeated_endpoints) {
        const auto& label = automaton.simple_labels().front();
        cgd::ltj::triple_pattern triple;
        triple.term_p = {label.graph_predicate, false};
        if (label.inverse) {
            triple.term_s = path.term_o;
            triple.term_o = path.term_s;
        } else {
            triple.term_s = path.term_s;
            triple.term_o = path.term_o;
        }
        append_triple(std::move(triple));
        return;
    }

    register_variable(path.term_s);
    register_variable(path.term_o);
    m_patterns.emplace_back(std::in_place_type<compiled_path_pattern>, path.term_s, path.term_o, std::move(automaton));
}

inline compiled_query::compiled_query(const query& source, const predicate_map_type& predicates,
                                      std::size_t predicate_count) {
    m_patterns.reserve(source.size());
    for (const auto& source_pattern : source) {
        if (const auto* triple = std::get_if<cgd::ltj::triple_pattern>(&source_pattern)) {
            append_triple(*triple);
        } else {
            append_path(std::get<path_pattern>(source_pattern), predicates, predicate_count);
        }
    }
}

} // namespace cgd::crpq

#endif // CGD_CRPQ_COMPILED_QUERY_HPP
