#ifndef CGD_BENCHMARKS_PATH_PARSER_HPP
#define CGD_BENCHMARKS_PATH_PARSER_HPP

#include <cctype>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

namespace cgd::benchmarks {

inline bool parse_uint64_id(std::string_view token, uint64_t& value) {
    if (token.empty()) {
        return false;
    }
    for (const char ch : token) {
        if (!std::isdigit(static_cast<unsigned char>(ch))) {
            return false;
        }
    }
    uint64_t parsed = 0;
    const auto [ptr, ec] = std::from_chars(token.data(), token.data() + token.size(), parsed);
    if (ec != std::errc{} || ptr != token.data() + token.size() || parsed == 0) {
        return false;
    }
    value = parsed;
    return true;
}

struct directed_expression {
    std::string forward;
    std::string inverse;
    bool is_group = false;
};

template <class PredicateIdMap, class PredicateMap>
class path_parser {
  private:
    const std::string& m_input;
    const PredicateIdMap& m_predicate_ids;
    PredicateMap& m_predicates;
    bool m_allow_numeric_ids = false;
    std::size_t m_position = 0;

    void skip_whitespace() {
        while (m_position < m_input.size() && std::isspace(static_cast<unsigned char>(m_input[m_position]))) {
            ++m_position;
        }
    }

    bool consume(char expected) {
        skip_whitespace();
        if (m_position < m_input.size() && m_input[m_position] == expected) {
            ++m_position;
            return true;
        }
        return false;
    }

    directed_expression parse_label() {
        skip_whitespace();
        if (m_position >= m_input.size()) {
            throw std::invalid_argument("expected an IRI in property path");
        }
        if (m_input[m_position] == '!') {
            throw std::invalid_argument("negated property sets ('!') are not supported");
        }
        if (m_input[m_position] != '<') {
            throw std::invalid_argument("expected an IRI in property path");
        }
        const auto close = m_input.find('>', m_position + 1);
        if (close == std::string::npos) {
            throw std::invalid_argument("unterminated predicate IRI");
        }
        const auto token = m_input.substr(m_position, close - m_position + 1);
        m_position = close + 1;

        const bool has_percent = token.size() > 2 && token[1] == '%';
        const auto base_token = has_percent ? "<" + token.substr(2) : token;
        uint64_t predicate_id = 0;
        const auto predicate = m_predicate_ids.find(base_token);
        if (predicate != m_predicate_ids.end()) {
            predicate_id = predicate->second;
        } else if (m_allow_numeric_ids) {
            if (base_token.size() <= 2 ||
                !parse_uint64_id(std::string_view(base_token).substr(1, base_token.size() - 2), predicate_id)) {
                throw std::invalid_argument("unknown predicate: " + token);
            }
        } else {
            // Predicate is absent from the graph dictionary: map to sentinel ID 0 (matches no edges)
            // so alternations like (<present>|<absent>) still evaluate the present branches.
            predicate_id = 0;
        }
        m_predicates[base_token] = predicate_id;
        if (has_percent) {
            return {token, base_token, false};
        }
        return {token, "<%" + token.substr(1), false};
    }

    directed_expression parse_primary() {
        if (consume('(')) {
            auto expression = parse_alternative();
            if (!consume(')')) {
                throw std::invalid_argument("unclosed property-path parenthesis");
            }
            if (!expression.is_group) {
                expression.forward = '(' + expression.forward + ')';
                expression.inverse = '(' + expression.inverse + ')';
            }
            expression.is_group = true;
            return expression;
        }
        return parse_label();
    }

    directed_expression parse_unary() {
        bool inverse = false;
        while (consume('^')) {
            inverse = !inverse;
        }

        auto expression = parse_primary();
        if (inverse) {
            std::swap(expression.forward, expression.inverse);
        }
        while (true) {
            skip_whitespace();
            if (m_position >= m_input.size() ||
                (m_input[m_position] != '*' && m_input[m_position] != '+' && m_input[m_position] != '?')) {
                break;
            }
            const auto closure = m_input[m_position++];
            if (expression.is_group) {
                expression.forward += closure;
                expression.inverse += closure;
            } else {
                expression.forward = '(' + expression.forward + ')' + closure;
                expression.inverse = '(' + expression.inverse + ')' + closure;
            }
            expression.is_group = false;
        }
        return expression;
    }

    directed_expression parse_sequence() {
        auto expression = parse_unary();
        while (consume('/')) {
            auto right = parse_unary();
            expression.forward = expression.forward + right.forward;
            expression.inverse = right.inverse + expression.inverse;
            expression.is_group = false;
        }
        return expression;
    }

    directed_expression parse_alternative() {
        auto expression = parse_sequence();
        while (consume('|')) {
            auto right = parse_sequence();
            expression.forward = '(' + expression.forward + '|' + right.forward + ')';
            expression.inverse = '(' + expression.inverse + '|' + right.inverse + ')';
            expression.is_group = true;
        }
        return expression;
    }

  public:
    path_parser(const std::string& input, const PredicateIdMap& predicate_ids, PredicateMap& predicates,
                bool allow_numeric_ids = false)
        : m_input(input), m_predicate_ids(predicate_ids), m_predicates(predicates),
          m_allow_numeric_ids(allow_numeric_ids) {}

    std::string parse() {
        auto expression = parse_alternative();
        skip_whitespace();
        if (m_position != m_input.size()) {
            throw std::invalid_argument("unexpected character in property path: '" +
                                        std::string(1, m_input[m_position]) + "'");
        }
        return expression.forward;
    }
};

} // namespace cgd::benchmarks

#endif // CGD_BENCHMARKS_PATH_PARSER_HPP
