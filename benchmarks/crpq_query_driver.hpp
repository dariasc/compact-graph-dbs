#ifndef CGD_BENCHMARKS_CRPQ_QUERY_DRIVER_HPP
#define CGD_BENCHMARKS_CRPQ_QUERY_DRIVER_HPP

#include <cctype>
#include <cstddef>
#include <cstdint>
#include <istream>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include <cgd/crpq/query.hpp>
#include <cgd/rpq/automaton.hpp>

#include "path_parser.hpp"

namespace crpq_query_driver {

using id_map_type = std::unordered_map<std::string, uint64_t>;
using predicate_map_type = cgd::rpq::automaton::predicate_map_type;

struct parsed_crpq {
    cgd::crpq::query query;
    predicate_map_type predicates;
    bool skip_flag = false;
    std::string error;
};

namespace detail {

constexpr const char* whitespace = " \t\r\n";

inline std::string trim(const std::string& value) {
    const auto begin = value.find_first_not_of(whitespace);
    if (begin == std::string::npos) {
        return {};
    }
    const auto end = value.find_last_not_of(whitespace);
    return value.substr(begin, end - begin + 1);
}

inline std::vector<std::string> split_patterns(const std::string& line) {
    std::vector<std::string> patterns;
    std::size_t begin = 0;
    bool in_iri = false;
    bool in_literal = false;
    bool escaped = false;

    for (std::size_t position = 0; position < line.size(); ++position) {
        const auto character = line[position];
        if (in_literal) {
            if (escaped) {
                escaped = false;
            } else if (character == '\\') {
                escaped = true;
            } else if (character == '"') {
                in_literal = false;
            }
            continue;
        }
        if (in_iri) {
            if (character == '>') {
                in_iri = false;
            }
            continue;
        }
        if (character == '<') {
            in_iri = true;
        } else if (character == '"') {
            in_literal = true;
        } else if (character == '.') {
            const auto pattern = trim(line.substr(begin, position - begin));
            if (!pattern.empty()) {
                patterns.push_back(pattern);
            }
            begin = position + 1;
        }
    }

    if (in_iri || in_literal) {
        throw std::invalid_argument("unterminated IRI or literal");
    }
    const auto final_pattern = trim(line.substr(begin));
    if (!final_pattern.empty()) {
        patterns.push_back(final_pattern);
    }
    return patterns;
}

struct pattern_parts {
    std::string subject;
    std::string predicate;
    std::string object;
};

inline pattern_parts split_pattern(const std::string& pattern) {
    const auto subject_end = pattern.find_first_of(whitespace);
    const auto object_separator = pattern.find_last_of(whitespace);
    if (subject_end == std::string::npos || object_separator == std::string::npos || object_separator <= subject_end) {
        throw std::invalid_argument("each pattern must contain a subject, predicate or path, and object");
    }

    const auto predicate_begin = pattern.find_first_not_of(whitespace, subject_end);
    const auto predicate_end = pattern.find_last_not_of(whitespace, object_separator);
    const auto object_begin = pattern.find_first_not_of(whitespace, object_separator);
    if (predicate_begin == std::string::npos || predicate_end == std::string::npos ||
        object_begin == std::string::npos || predicate_begin > predicate_end) {
        throw std::invalid_argument("each pattern must contain a subject, predicate or path, and object");
    }

    return {pattern.substr(0, subject_end), pattern.substr(predicate_begin, predicate_end - predicate_begin + 1),
            pattern.substr(object_begin)};
}

inline bool is_variable(const std::string& token) {
    if (token.size() < 2 || token.front() != '?') {
        return false;
    }
    for (std::size_t position = 1; position < token.size(); ++position) {
        const auto character = static_cast<unsigned char>(token[position]);
        if (!std::isalnum(character) && character != '_') {
            return false;
        }
    }
    return true;
}

class variable_table {
  private:
    std::unordered_map<std::string, uint64_t> m_variables;

  public:
    uint64_t get(const std::string& variable) {
        const auto found = m_variables.find(variable);
        if (found != m_variables.end()) {
            return found->second;
        }
        const auto id = static_cast<uint64_t>(m_variables.size());
        m_variables.emplace(variable, id);
        return id;
    }
};

inline cgd::ltj::term_pattern parse_term(const std::string& token, const id_map_type& nodes,
                                         variable_table& variables, bool numeric_ids = false) {
    if (is_variable(token)) {
        return {variables.get(token), true};
    }
    if (numeric_ids) {
        uint64_t id = 0;
        if (!cgd::benchmarks::parse_uint64_id(token, id)) {
            throw std::invalid_argument("invalid numeric subject/object ID: " + token);
        }
        return {id, false};
    }
    const auto constant = nodes.find(token);
    if (constant == nodes.end()) {
        throw std::invalid_argument("unknown subject/object term: " + token);
    }
    return {constant->second, false};
}

using directed_expression = cgd::benchmarks::directed_expression;
using path_parser = cgd::benchmarks::path_parser<id_map_type, predicate_map_type>;

} // namespace detail

inline parsed_crpq parse_query_line(const std::string& input_line, const id_map_type& nodes,
                                    const id_map_type& predicate_ids, bool numeric_ids = false) {
    parsed_crpq parsed;
    try {
        const auto patterns = detail::split_patterns(input_line);
        if (patterns.empty()) {
            throw std::invalid_argument("query is empty");
        }

        detail::variable_table variables;
        parsed.query.reserve(patterns.size());
        for (const auto& pattern : patterns) {
            const auto parts = detail::split_pattern(pattern);
            const auto subject = detail::parse_term(parts.subject, nodes, variables, numeric_ids);
            const auto object = detail::parse_term(parts.object, nodes, variables, numeric_ids);
            uint64_t bare_predicate_id = 0;
            if (detail::is_variable(parts.predicate)) {
                parsed.query.emplace_back(
                    cgd::ltj::triple_pattern{subject, {variables.get(parts.predicate), true}, object});
            } else if (numeric_ids && cgd::benchmarks::parse_uint64_id(parts.predicate, bare_predicate_id)) {
                parsed.query.emplace_back(
                    cgd::ltj::triple_pattern{subject, {bare_predicate_id, false}, object});
            } else {
                detail::path_parser parser(parts.predicate, predicate_ids, parsed.predicates, numeric_ids);
                parsed.query.emplace_back(cgd::crpq::path_pattern{subject, parser.parse(), object});
            }
        }
    } catch (const std::exception& error) {
        parsed = parsed_crpq{};
        parsed.skip_flag = true;
        parsed.error = error.what();
    }
    return parsed;
}

inline bool read_next_query(std::istream& input, const id_map_type& nodes, const id_map_type& predicates,
                            uint64_t& query_number, parsed_crpq& parsed, bool numeric_ids = false) {
    std::string line;
    if (!std::getline(input, line)) {
        return false;
    }
    ++query_number;
    parsed = parse_query_line(line, nodes, predicates, numeric_ids);
    return true;
}

} // namespace crpq_query_driver

#endif // CGD_BENCHMARKS_CRPQ_QUERY_DRIVER_HPP
