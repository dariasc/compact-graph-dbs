#ifndef QUERY_DRIVER_COMMON_HPP
#define QUERY_DRIVER_COMMON_HPP

#include <cstdint>
#include <exception>
#include <fstream>
#include <string>
#include <unordered_map>

namespace query_driver {

using id_map_type = std::unordered_map<std::string, uint64_t>;

struct parsed_rpq {
    id_map_type pred_map;
    std::string query;
    uint64_t s_id = 0;
    uint64_t o_id = 0;
    uint64_t s_variable_id = 0;
    uint64_t o_variable_id = 1;
    bool flag_s = false;
    bool flag_o = false;
    bool skip_flag = false;
};

namespace detail {

constexpr const char* whitespace = " \t\r\n";

inline bool is_whitespace(char character) {
    return character == ' ' || character == '\t' || character == '\r' || character == '\n';
}

struct query_parts {
    std::string subject;
    std::string path;
    std::string object;
};

inline bool split_query_line(const std::string& input, query_parts& parts) {
    const auto line_begin = input.find_first_not_of(whitespace);
    const auto line_end = input.find_last_not_of(whitespace);
    if (line_begin == std::string::npos) {
        return false;
    }

    const auto subject_end = input.find_first_of(whitespace, line_begin);
    const auto object_separator = input.find_last_of(whitespace, line_end);
    if (subject_end == std::string::npos || object_separator == std::string::npos || object_separator <= subject_end) {
        return false;
    }

    const auto path_begin = input.find_first_not_of(whitespace, subject_end);
    const auto path_end = input.find_last_not_of(whitespace, object_separator);
    if (path_begin == std::string::npos || path_end == std::string::npos || path_begin > path_end) {
        return false;
    }

    parts.subject = input.substr(line_begin, subject_end - line_begin);
    parts.path = input.substr(path_begin, path_end - path_begin + 1);
    parts.object = input.substr(object_separator + 1, line_end - object_separator);
    return true;
}

inline bool parse_endpoint(const std::string& token, const id_map_type& nodes, bool& is_bound, uint64_t& id,
                           std::string& variable) {
    if (!token.empty() && token.front() == '?') {
        if (token.size() == 1) {
            return false;
        }
        is_bound = false;
        variable = token;
        return true;
    }

    is_bound = true;
    const auto node = nodes.find(token);
    if (node == nodes.end()) {
        return false;
    }
    id = node->second;
    return true;
}

inline bool append_predicate(const std::string& token, const id_map_type& predicates, parsed_rpq& parsed) {
    const bool inverse = token.size() > 2 && token[1] == '%';
    const auto base_token = inverse ? "<" + token.substr(2) : token;
    const auto predicate = predicates.find(base_token);
    if (predicate == predicates.end()) {
        return false;
    }

    parsed.query += token;
    parsed.pred_map[base_token] = predicate->second;
    return true;
}

inline bool parse_path(const std::string& path, const id_map_type& predicates, parsed_rpq& parsed) {
    for (std::size_t position = 0; position < path.size();) {
        const auto character = path[position];
        if (character == '/' || is_whitespace(character)) {
            ++position;
            continue;
        }
        if (character == '<') {
            const auto predicate_end = path.find('>', position + 1);
            if (predicate_end == std::string::npos) {
                return false;
            }
            const auto token = path.substr(position, predicate_end - position + 1);
            if (!append_predicate(token, predicates, parsed)) {
                return false;
            }
            position = predicate_end + 1;
            continue;
        }

        parsed.query += character == '^' ? '%' : character;
        ++position;
    }
    return !parsed.query.empty();
}

} // namespace detail

inline void load_id_map(const std::string& path, id_map_type& map) {
    std::ifstream ifs(path, std::ifstream::in);
    uint64_t id;
    std::string value;
    std::string line;

    while (std::getline(ifs, line)) {
        auto space = line.find(' ');
        id = std::stoull(line.substr(0, space));
        value = line.substr(space + 1);
        map[value] = id;
    }
}

inline parsed_rpq parse_query_line(const std::string& input_line, const id_map_type& map_SO, const id_map_type& map_P) {
    parsed_rpq parsed;
    detail::query_parts parts;
    if (!detail::split_query_line(input_line, parts)) {
        parsed.skip_flag = true;
        return parsed;
    }

    std::string subject_variable;
    std::string object_variable;
    const bool valid_subject =
        detail::parse_endpoint(parts.subject, map_SO, parsed.flag_s, parsed.s_id, subject_variable);
    const bool valid_object = detail::parse_endpoint(parts.object, map_SO, parsed.flag_o, parsed.o_id, object_variable);
    if (!valid_subject || !valid_object || !detail::parse_path(parts.path, map_P, parsed)) {
        parsed.skip_flag = true;
        return parsed;
    }

    if (!parsed.flag_s && !parsed.flag_o && subject_variable == object_variable) {
        parsed.o_variable_id = parsed.s_variable_id;
    }
    return parsed;
}

inline bool read_next_query(std::istream& input, const id_map_type& map_SO, const id_map_type& map_P, uint64_t& q,
                            parsed_rpq& parsed) {
    std::string line;
    if (!std::getline(input, line))
        return false;

    ++q;
    if (line.empty()) {
        parsed = parsed_rpq{};
        parsed.skip_flag = true;
        return true;
    }

    try {
        parsed = parse_query_line(line, map_SO, map_P);
    } catch (const std::exception&) {
        parsed = parsed_rpq{};
        parsed.skip_flag = true;
    }
    return true;
}

} // namespace query_driver

#endif
