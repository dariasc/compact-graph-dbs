#include <cgd/rpq/automaton.hpp>

#include <algorithm>
#include <array>
#include <cassert>
#include <limits>
#include <stdexcept>
#include <unordered_map>
#include <utility>
#include <vector>


#include "parser.hpp"
#include "regular.hpp"

namespace cgd::rpq {

using detail::nrgrep::freeTree;
using detail::nrgrep::parse;
using detail::nrgrep::regularData;
using detail::nrgrep::regularFree;
using detail::nrgrep::regularPreproc;
using detail::nrgrep::Tree;

namespace {

struct label_key {
    uint64_t predicate;
    bool inverse;

    bool operator==(const label_key& other) const {
        return predicate == other.predicate && inverse == other.inverse;
    }
};

struct label_key_hash {
    std::size_t operator()(const label_key& key) const {
        return std::hash<uint64_t>{}(key.predicate) ^ (std::hash<bool>{}(key.inverse) << 1U);
    }
};

struct regular_data_deleter {
    void operator()(regularData* data) const noexcept {
        regularFree(data);
    }
};

using regular_data_ptr = std::unique_ptr<regularData, regular_data_deleter>;

struct tree_deleter {
    void operator()(Tree* tree) const noexcept {
        freeTree(tree);
    }
};

regular_data_ptr build_nfa(const std::string& pattern) {
    if (pattern.size() > static_cast<std::size_t>(std::numeric_limits<int>::max())) {
        throw std::length_error("RPQ expression is too large for the NFA parser");
    }

    const auto length = static_cast<int>(pattern.size());
    std::vector<Tree*> positions(pattern.size());
    std::unique_ptr<Tree, tree_deleter> tree(parse(pattern.c_str(), length, positions.data()));
    if (!tree) {
        return regular_data_ptr{};
    }
    return regular_data_ptr(regularPreproc(pattern.c_str(), tree.get(), positions.data()));
}

std::string normalize_inverse_syntax(std::string expression) {
    for (const auto& spelling : {std::string("%<"), std::string("^<")}) {
        std::size_t position = 0;
        while ((position = expression.find(spelling, position)) != std::string::npos) {
            expression.erase(position, 1);
            expression.insert(position + 1, "%");
            position += 2;
        }
    }
    return expression;
}

bool is_parser_metacharacter(automaton::predicate_type value) {
    switch (static_cast<char>(value)) {
    case '#':
    case '(':
    case ')':
    case '*':
    case '+':
    case '.':
    case '?':
        return true;
    default:
        return false;
    }
}

void append_encoded_predicate(std::string& pattern, automaton::predicate_type value) {
    if (is_parser_metacharacter(value)) {
        pattern.push_back('\\');
    }
    pattern.push_back(static_cast<char>(value));
}

void append_operators(std::string& pattern, const std::string& expression, std::size_t offset, std::size_t count) {
    const auto end = count == std::string::npos ? expression.size() : offset + count;
    for (auto position = offset; position < end; ++position) {
        const auto value = expression[position];
        if (value != '/' && value != '|' && value != '*' && value != '+' && value != '?' && value != '(' &&
            value != ')') {
            throw std::invalid_argument("unsupported character outside an RPQ predicate");
        }
        if (value != '/') {
            pattern.push_back(value);
        }
    }
}

struct classification_token {
    bool is_label = false;
    char operation = 0;
    automaton::label_type label;
};

const automaton::label_type* find_encoded_label(const std::vector<automaton::label_type>& labels, char value) {
    const auto encoded = static_cast<automaton::predicate_type>(static_cast<unsigned char>(value));
    const auto match = std::find_if(labels.begin(), labels.end(), [encoded](const automaton::label_type& label) {
        return label.automaton_predicate == encoded;
    });
    return match == labels.end() ? nullptr : &*match;
}

std::vector<classification_token> classification_tokens(const std::string& pattern,
                                                        const std::vector<automaton::label_type>& labels) {
    std::vector<classification_token> tokens;
    tokens.reserve(pattern.size());
    for (std::size_t position = 0; position < pattern.size(); ++position) {
        char value = pattern[position];
        if (value == '\\' && position + 1 < pattern.size()) {
            value = pattern[++position];
        }
        if (const auto* label = find_encoded_label(labels, value)) {
            tokens.push_back(classification_token{true, 0, *label});
        } else {
            tokens.push_back(classification_token{false, value, {}});
        }
    }
    return tokens;
}

std::pair<std::size_t, std::size_t> strip_outer_parentheses(const std::vector<classification_token>& tokens) {
    std::size_t begin = 0;
    std::size_t end = tokens.size();
    while (end - begin >= 2 && !tokens[begin].is_label && tokens[begin].operation == '(' && !tokens[end - 1].is_label &&
           tokens[end - 1].operation == ')') {
        std::size_t depth = 0;
        bool encloses_expression = true;
        for (auto position = begin; position < end; ++position) {
            if (!tokens[position].is_label && tokens[position].operation == '(') {
                ++depth;
            } else if (!tokens[position].is_label && tokens[position].operation == ')') {
                if (depth == 0) {
                    encloses_expression = false;
                    break;
                }
                --depth;
                if (depth == 0 && position + 1 != end) {
                    encloses_expression = false;
                    break;
                }
            }
        }
        if (!encloses_expression || depth != 0) {
            break;
        }
        ++begin;
        --end;
    }
    return {begin, end};
}

automaton::expression_kind classify_simple_expression(const std::string& pattern,
                                                      const std::vector<automaton::label_type>& labels,
                                                      std::vector<automaton::label_type>& simple_labels) {
    const auto tokens = classification_tokens(pattern, labels);
    const auto bounds = strip_outer_parentheses(tokens);
    const auto begin = bounds.first;
    const auto end = bounds.second;
    if (begin == end) {
        return automaton::expression_kind::generic;
    }

    bool is_path = true;
    for (auto position = begin; position < end; ++position) {
        if (!tokens[position].is_label) {
            is_path = false;
            break;
        }
        simple_labels.push_back(tokens[position].label);
    }
    if (is_path) {
        if (simple_labels.size() == 1) {
            return automaton::expression_kind::single_label;
        }
        if (simple_labels.size() == 2) {
            return automaton::expression_kind::two_label_path;
        }
    }

    simple_labels.clear();
    bool expects_label = true;
    for (auto position = begin; position < end; ++position) {
        if (expects_label) {
            if (!tokens[position].is_label) {
                simple_labels.clear();
                return automaton::expression_kind::generic;
            }
            simple_labels.push_back(tokens[position].label);
        } else if (tokens[position].is_label || tokens[position].operation != '|') {
            simple_labels.clear();
            return automaton::expression_kind::generic;
        }
        expects_label = !expects_label;
    }
    if (expects_label || simple_labels.size() < 2) {
        simple_labels.clear();
        return automaton::expression_kind::generic;
    }
    return automaton::expression_kind::alternatives;
}

} // namespace

class automaton::impl {
  public:
    enum class direction { forward, backward };

    mutable regular_data_ptr machine;
    mutable std::array<state_type, detail::nrgrep::SIGMA> predicate_masks{};
    std::vector<label_type> labels;
    expression_kind expression_shape = expression_kind::generic;
    std::vector<label_type> simple_expression_labels;
    std::string encoded_pattern;

    struct predicate_rank_table {
        std::vector<uint64_t> bits;
        std::vector<uint16_t> prefix_rank;
        std::vector<uint8_t> rank_to_automaton;
        std::size_t max_predicate = 0;

        void build(std::size_t max_p, const std::vector<std::pair<predicate_type, uint8_t>>& entries) {
            max_predicate = max_p;
            bits.clear();
            prefix_rank.clear();
            rank_to_automaton.clear();

            if (entries.empty()) {
                return;
            }

            const std::size_t words = (max_p + 64) / 64;
            bits.assign(words, 0);
            prefix_rank.assign(words, 0);

            auto sorted = entries;
            std::sort(sorted.begin(), sorted.end());

            for (const auto& [p, auto_p] : sorted) {
                if (p <= max_p) {
                    bits[p >> 6] |= (1ULL << (p & 63));
                    rank_to_automaton.push_back(auto_p);
                }
            }

            uint16_t cum = 0;
            for (std::size_t i = 0; i < words; ++i) {
                prefix_rank[i] = cum;
                cum += static_cast<uint16_t>(__builtin_popcountll(bits[i]));
            }
        }

        inline uint8_t lookup(predicate_type p) const {
            if (p > max_predicate || bits.empty()) {
                return 0;
            }
            const uint64_t word = bits[p >> 6];
            const uint64_t mask = 1ULL << (p & 63);
            if ((word & mask) == 0) {
                return 0;
            }
            const std::size_t rank =
                static_cast<std::size_t>(prefix_rank[p >> 6]) +
                static_cast<std::size_t>(__builtin_popcountll(word & (mask - 1)));
            return rank < rank_to_automaton.size() ? rank_to_automaton[rank] : 0;
        }
    };

    predicate_rank_table normal_predicates;
    predicate_rank_table inverse_predicates;

    impl(const std::string& expression, const predicate_map_type& predicates, std::size_t predicate_count = 0) {
        const auto normalized = normalize_inverse_syntax(expression);
        std::unordered_map<label_key, predicate_type, label_key_hash> assigned;
        predicate_type next_id = 1;
        std::string pattern;
        pattern.reserve(normalized.size());

        std::size_t cursor = 0;
        while (cursor < normalized.size()) {
            const auto open = normalized.find('<', cursor);
            if (open == std::string::npos) {
                append_operators(pattern, normalized, cursor, std::string::npos);
                break;
            }
            const auto close = normalized.find('>', open + 1);
            if (close == std::string::npos) {
                throw std::invalid_argument("unterminated RPQ predicate");
            }

            append_operators(pattern, normalized, cursor, open - cursor);
            const auto token = normalized.substr(open, close - open + 1);
            const bool inverse = token.size() > 2 && token[1] == '%';
            const auto base_token = inverse ? "<" + token.substr(2) : token;
            const auto predicate = predicates.find(base_token);
            if (predicate == predicates.end()) {
                throw std::invalid_argument("unknown RPQ predicate: " + base_token);
            }

            const label_key key{predicate->second, inverse};
            auto assigned_label = assigned.find(key);
            if (assigned_label == assigned.end()) {
                if (next_id >= static_cast<predicate_type>(detail::nrgrep::SIGMA)) {
                    throw std::length_error("RPQ expression has too many distinct directed predicates");
                }
                assigned_label = assigned.emplace(key, next_id).first;
                labels.push_back(label_type{key.predicate, next_id, key.inverse});
                ++next_id;
            }
            append_encoded_predicate(pattern, assigned_label->second);
            cursor = close + 1;
        }

        expression_shape = classify_simple_expression(pattern, labels, simple_expression_labels);
        encoded_pattern = std::move(pattern);
        std::sort(labels.begin(), labels.end(), [](const label_type& left, const label_type& right) {
            return left.graph_predicate < right.graph_predicate ||
                   (left.graph_predicate == right.graph_predicate && left.inverse < right.inverse);
        });

        std::size_t max_pred = predicate_count > 0 ? predicate_count - 1 : 0;
        for (const auto& [name, id] : predicates) {
            if (id > max_pred) {
                max_pred = id;
            }
        }
        for (const auto& label : labels) {
            if (label.graph_predicate > max_pred) {
                max_pred = label.graph_predicate;
            }
        }

        std::vector<std::pair<predicate_type, uint8_t>> normal_entries;
        std::vector<std::pair<predicate_type, uint8_t>> inverse_entries;
        for (const auto& label : labels) {
            if (label.graph_predicate == 0) {
                continue;
            }
            if (label.inverse) {
                inverse_entries.emplace_back(label.graph_predicate, static_cast<uint8_t>(label.automaton_predicate));
            } else {
                normal_entries.emplace_back(label.graph_predicate, static_cast<uint8_t>(label.automaton_predicate));
            }
        }
        normal_predicates.build(max_pred, normal_entries);
        inverse_predicates.build(max_pred, inverse_entries);

        if (expression_shape == expression_kind::generic) {
            initialize_machine();
        }
    }

    void initialize_machine() const {
        if (machine) {
            return;
        }
        auto built = build_nfa(encoded_pattern);
        if (!built) {
            return;
        }
        if (built->slices != 1) {
            throw std::length_error("RPQ automata requiring more than one transition slice are unsupported");
        }
        for (const auto& label : labels) {
            predicate_masks[label.automaton_predicate] = *(built->B[label.automaton_predicate]);
        }
        machine = std::move(built);
    }

    active_predicates_entry get_active_predicates(state_type states, bool inverse, direction traversal) const {
        active_predicates_entry entry;
        if (states == 0) {
            return entry;
        }
        initialize_machine();
        for (const auto& label : labels) {
            if (label.inverse != inverse) {
                continue;
            }
            const auto next_states = next(states, label.automaton_predicate, traversal);
            if (next_states != 0) {
                entry.predicates.push_back(active_predicate{label.graph_predicate, next_states});
            }
        }
        return entry;
    }

    bool valid() const {
        return expression_shape != expression_kind::generic || static_cast<bool>(machine);
    }

    state_type next_graph(state_type states, predicate_type graph_predicate, bool inverse, direction traversal) const {
        const auto automaton_predicate = (inverse ? inverse_predicates : normal_predicates).lookup(graph_predicate);
        if (automaton_predicate == 0) {
            return 0;
        }
        return next(states, automaton_predicate, traversal);
    }

    state_type next(state_type states, predicate_type predicate, direction traversal) const {
        if (predicate >= predicate_masks.size() || predicate_masks[predicate] == 0) {
            return 0;
        }
        if (traversal == direction::forward) {
            return *(machine->fwdTrans[0][states]) & predicate_masks[predicate];
        }
        return *(machine->bwdTrans[0][states & predicate_masks[predicate]]);
    }

    state_type forward_candidates(state_type states) const {
        return *(machine->fwdTrans[0][states]);
    }

    state_type graph_label_mask(predicate_type graph_predicate, bool inverse) const {
        const auto automaton_predicate = (inverse ? inverse_predicates : normal_predicates).lookup(graph_predicate);
        if (automaton_predicate == 0) {
            return 0;
        }
        return predicate_masks[automaton_predicate];
    }

    bool accepts(state_type states, direction traversal) const {
        return traversal == direction::forward ? states & *(machine->final) : states & 1U;
    }
};

automaton::automaton(const std::string& expression, const predicate_map_type& predicates, std::size_t predicate_count)
    : m_impl(new impl(expression, predicates, predicate_count)) {
    if (!m_impl->valid()) {
        throw std::invalid_argument("invalid RPQ expression");
    }
}

automaton::~automaton() = default;

automaton::automaton(automaton&&) noexcept = default;

automaton& automaton::operator=(automaton&&) noexcept = default;

bool automaton::valid() const {
    return m_impl && m_impl->valid();
}

automaton::state_type automaton::initial_states() const {
    m_impl->initialize_machine();
    if (!m_impl->machine) {
        throw std::logic_error("invalid RPQ automaton");
    }
    return *(m_impl->machine->initial);
}

automaton::state_type automaton::final_states() const {
    m_impl->initialize_machine();
    if (!m_impl->machine) {
        throw std::logic_error("invalid RPQ automaton");
    }
    return *(m_impl->machine->final);
}

automaton::state_type automaton::next_forward(state_type states, predicate_type predicate) const {
    return m_impl->next(states, predicate, impl::direction::forward);
}

automaton::state_type automaton::next_backward(state_type states, predicate_type predicate) const {
    return m_impl->next(states, predicate, impl::direction::backward);
}

automaton::state_type automaton::next_forward_graph(state_type states, predicate_type predicate, bool inverse) const {
    return m_impl->next_graph(states, predicate, inverse, impl::direction::forward);
}

automaton::state_type automaton::next_backward_graph(state_type states, predicate_type predicate, bool inverse) const {
    return m_impl->next_graph(states, predicate, inverse, impl::direction::backward);
}

automaton::state_type automaton::forward_candidates(state_type states) const {
    return m_impl->forward_candidates(states);
}

automaton::state_type automaton::graph_label_mask(predicate_type predicate, bool inverse) const {
    return m_impl->graph_label_mask(predicate, inverse);
}

bool automaton::accepts_forward(state_type states) const {
    return m_impl->accepts(states, impl::direction::forward);
}

bool automaton::accepts_backward(state_type states) const {
    return m_impl->accepts(states, impl::direction::backward);
}

automaton::active_predicates_entry automaton::active_predicates_forward(state_type states) const {
    return m_impl->get_active_predicates(states, false, impl::direction::forward);
}

automaton::active_predicates_entry automaton::active_predicates_forward_inverse(state_type states) const {
    return m_impl->get_active_predicates(states, true, impl::direction::forward);
}

automaton::active_predicates_entry automaton::active_predicates_backward(state_type states) const {
    return m_impl->get_active_predicates(states, false, impl::direction::backward);
}

automaton::active_predicates_entry automaton::active_predicates_backward_inverse(state_type states) const {
    return m_impl->get_active_predicates(states, true, impl::direction::backward);
}

const std::vector<automaton::label_type>& automaton::labels() const {
    return m_impl->labels;
}

automaton::expression_kind automaton::kind() const {
    return m_impl ? m_impl->expression_shape : expression_kind::generic;
}

const std::vector<automaton::label_type>& automaton::simple_labels() const {
    static const std::vector<label_type> empty;
    return m_impl ? m_impl->simple_expression_labels : empty;
}

} // namespace rpq
