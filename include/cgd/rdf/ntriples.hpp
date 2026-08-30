#ifndef CGD_RDF_NTRIPLES_HPP
#define CGD_RDF_NTRIPLES_HPP

#include <array>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>

namespace cgd::rdf::ntriples {

enum class line_kind { blank, triple, invalid };

struct parse_result {
    line_kind kind = line_kind::blank;
    std::array<std::string, 3> terms;
    std::size_t column = 0;
    std::string message;
};

namespace detail {

class line_parser {
  private:
    std::string_view m_line;
    std::size_t m_position = 0;
    parse_result m_result;

    static bool is_space(char value) {
        return value == ' ' || value == '\t';
    }

    static bool is_hex(char value) {
        return std::isxdigit(static_cast<unsigned char>(value)) != 0;
    }

    static bool is_ascii_alpha(char value) {
        return (value >= 'A' && value <= 'Z') || (value >= 'a' && value <= 'z');
    }

    static bool is_ascii_digit(char value) {
        return value >= '0' && value <= '9';
    }

    static bool is_blank_label_start(char value) {
        return is_ascii_alpha(value) || is_ascii_digit(value) || value == '_' || value == ':' ||
               static_cast<unsigned char>(value) >= 0x80;
    }

    static bool is_blank_label_char(char value) {
        return is_blank_label_start(value) || value == '-' || value == '.';
    }

    bool at_end() const {
        return m_position == m_line.size();
    }

    void skip_space() {
        while (!at_end() && is_space(m_line[m_position])) {
            ++m_position;
        }
    }

    bool fail(std::string message, std::size_t position = std::string_view::npos) {
        m_result.kind = line_kind::invalid;
        m_result.column = (position == std::string_view::npos ? m_position : position) + 1;
        m_result.message = std::move(message);
        return false;
    }

    bool parse_unicode_escape() {
        const auto escape_position = m_position;
        if (at_end() || (m_line[m_position] != 'u' && m_line[m_position] != 'U')) {
            return fail("invalid escape sequence", escape_position);
        }

        const auto digits = m_line[m_position] == 'u' ? std::size_t{4} : std::size_t{8};
        ++m_position;
        if (digits > m_line.size() - m_position) {
            return fail("incomplete Unicode escape", escape_position);
        }
        uint32_t code_point = 0;
        for (std::size_t i = 0; i < digits; ++i) {
            const auto digit = m_line[m_position + i];
            if (!is_hex(digit)) {
                return fail("invalid Unicode escape", m_position + i);
            }
            code_point <<= 4U;
            if (digit >= '0' && digit <= '9') {
                code_point += static_cast<uint32_t>(digit - '0');
            } else if (digit >= 'A' && digit <= 'F') {
                code_point += static_cast<uint32_t>(digit - 'A' + 10);
            } else {
                code_point += static_cast<uint32_t>(digit - 'a' + 10);
            }
        }
        m_position += digits;
        if (code_point > 0x10FFFF || (code_point >= 0xD800 && code_point <= 0xDFFF)) {
            return fail("Unicode escape is not a valid scalar value", escape_position);
        }
        return true;
    }

    bool parse_iri(std::string& term) {
        const auto begin = m_position++;
        while (!at_end()) {
            const auto value = m_line[m_position++];
            if (value == '>') {
                term.assign(m_line.substr(begin, m_position - begin));
                return true;
            }
            if (value == '\\') {
                if (!parse_unicode_escape()) {
                    return false;
                }
                continue;
            }
            const auto byte = static_cast<unsigned char>(value);
            if (byte <= 0x20 || value == '<' || value == '"' || value == '{' || value == '}' || value == '|' ||
                value == '^' || value == '`') {
                return fail("invalid character in IRI", m_position - 1);
            }
        }
        return fail("unterminated IRI", begin);
    }

    bool parse_blank_node(std::string& term) {
        const auto begin = m_position;
        m_position += 2;
        const auto label_begin = m_position;
        while (!at_end() && !is_space(m_line[m_position])) {
            if (m_line[m_position] == '#' ||
                (m_line[m_position] == '.' && (m_position + 1 == m_line.size() || is_space(m_line[m_position + 1]) ||
                                               m_line[m_position + 1] == '#'))) {
                break;
            }
            if (!is_blank_label_char(m_line[m_position]) ||
                (m_position == label_begin && !is_blank_label_start(m_line[m_position]))) {
                return fail("invalid character in blank node label");
            }
            ++m_position;
        }
        if (m_position == label_begin) {
            return fail("blank node label is empty", begin);
        }
        term.assign(m_line.substr(begin, m_position - begin));
        return true;
    }

    bool parse_literal(std::string& term) {
        const auto begin = m_position++;
        bool closed = false;
        while (!at_end()) {
            const auto value = m_line[m_position++];
            if (value == '"') {
                closed = true;
                break;
            }
            if (value == '\\') {
                if (at_end()) {
                    return fail("incomplete literal escape", m_position - 1);
                }
                const auto escaped = m_line[m_position];
                if (escaped == 'u' || escaped == 'U') {
                    if (!parse_unicode_escape()) {
                        return false;
                    }
                } else if (std::string_view("tbnrf\\\"'").find(escaped) != std::string_view::npos) {
                    ++m_position;
                } else {
                    return fail("invalid literal escape", m_position);
                }
                continue;
            }
            if (value == '\r' || value == '\n') {
                return fail("line break in literal", m_position - 1);
            }
        }
        if (!closed) {
            return fail("unterminated literal", begin);
        }

        if (!at_end() && m_line[m_position] == '@') {
            const auto tag_begin = ++m_position;
            if (at_end() || !is_ascii_alpha(m_line[m_position])) {
                return fail("invalid language tag", tag_begin);
            }
            while (!at_end() && is_ascii_alpha(m_line[m_position])) {
                ++m_position;
            }
            while (!at_end() && m_line[m_position] == '-') {
                const auto part_begin = ++m_position;
                while (!at_end() && (is_ascii_alpha(m_line[m_position]) || is_ascii_digit(m_line[m_position]))) {
                    ++m_position;
                }
                if (m_position == part_begin) {
                    return fail("invalid language tag", part_begin);
                }
            }
        } else if (m_position + 1 < m_line.size() && m_line[m_position] == '^' && m_line[m_position + 1] == '^') {
            m_position += 2;
            if (at_end() || m_line[m_position] != '<') {
                return fail("literal datatype must be an IRI");
            }
            std::string datatype;
            if (!parse_iri(datatype)) {
                return false;
            }
        }

        term.assign(m_line.substr(begin, m_position - begin));
        return true;
    }

    bool parse_term(std::string& term, bool subject, bool predicate) {
        if (at_end()) {
            return fail("missing RDF term");
        }
        if (m_line[m_position] == '<') {
            return parse_iri(term);
        }
        if (!predicate && m_position + 1 < m_line.size() && m_line[m_position] == '_' &&
            m_line[m_position + 1] == ':') {
            return parse_blank_node(term);
        }
        if (!subject && !predicate && m_line[m_position] == '"') {
            return parse_literal(term);
        }
        return fail(predicate ? "predicate must be an IRI" : "invalid RDF term");
    }

  public:
    explicit line_parser(std::string_view line) : m_line(line) {}

    parse_result parse() {
        if (!m_line.empty() && m_line.back() == '\r') {
            m_line.remove_suffix(1);
        }
        if (m_line.size() >= 3 && static_cast<unsigned char>(m_line[0]) == 0xEF &&
            static_cast<unsigned char>(m_line[1]) == 0xBB && static_cast<unsigned char>(m_line[2]) == 0xBF) {
            m_position = 3;
        }

        skip_space();
        if (at_end() || m_line[m_position] == '#') {
            return m_result;
        }

        if (!parse_term(m_result.terms[0], true, false)) {
            return m_result;
        }
        if (at_end() || !is_space(m_line[m_position])) {
            fail("expected whitespace after subject");
            return m_result;
        }
        skip_space();
        if (!parse_term(m_result.terms[1], false, true)) {
            return m_result;
        }
        if (at_end() || !is_space(m_line[m_position])) {
            fail("expected whitespace after predicate");
            return m_result;
        }
        skip_space();
        if (!parse_term(m_result.terms[2], false, false)) {
            return m_result;
        }

        skip_space();
        if (at_end() || m_line[m_position] != '.') {
            fail("expected '.' after object");
            return m_result;
        }
        ++m_position;
        skip_space();
        if (!at_end() && m_line[m_position] != '#') {
            fail("unexpected content after triple");
            return m_result;
        }

        m_result.kind = line_kind::triple;
        return m_result;
    }
};

} // namespace detail

inline parse_result parse_line(std::string_view line) {
    return detail::line_parser(line).parse();
}

} // namespace cgd::rdf::ntriples

#endif // CGD_RDF_NTRIPLES_HPP
