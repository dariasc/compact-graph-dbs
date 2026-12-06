#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstdint>
#include <deque>
#include <set>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

#include <cgd/rpq/algorithm.hpp>
#include <cgd/rpq/session.hpp>

namespace {

using pair_type = std::pair<uint64_t, uint64_t>;
using result_type = std::vector<pair_type>;

struct oracle_state {
    uint64_t node;
    uint64_t states;

    bool operator==(const oracle_state& other) const {
        return node == other.node && states == other.states;
    }
};

struct oracle_state_hash {
    std::size_t operator()(const oracle_state& value) const {
        return std::hash<uint64_t>{}(value.node) ^ (std::hash<uint64_t>{}(value.states) << 1U);
    }
};

result_type normalize(result_type result) {
    std::sort(result.begin(), result.end());
    result.erase(std::unique(result.begin(), result.end()), result.end());
    return result;
}

template <class Index>
void compare_session_with_result(cgd::rpq::algorithm<Index>& algorithm, const cgd::rpq::term& left,
                                 const cgd::rpq::term& right, cgd::rpq::evaluation strategy,
                                 const result_type& expected_pairs) {
    if (left.is_variable == right.is_variable) {
        return;
    }

    const auto direction = left.is_variable ? cgd::rpq::direction::backward : cgd::rpq::direction::forward;
    const auto anchor = left.is_variable ? right.value : left.value;
    cgd::rpq::session<Index> session(algorithm, direction, anchor, strategy);
    cgd::query::execution_context context;
    std::vector<uint64_t> actual;
    for (auto value = session.next(context); value != 0; value = session.next(context)) {
        actual.push_back(value);
    }
    std::sort(actual.begin(), actual.end());

    std::vector<uint64_t> expected;
    expected.reserve(expected_pairs.size());
    for (const auto& pair : expected_pairs) {
        expected.push_back(left.is_variable ? pair.first : pair.second);
    }
    std::sort(expected.begin(), expected.end());
    expected.erase(std::unique(expected.begin(), expected.end()), expected.end());
    REQUIRE(actual == expected);
}

std::vector<cgd::rdf::triple> generated_graph() {
    // Deterministic and deliberately irregular: cycles, duplicate edges, nodes
    // occurring in only one triple role, and three predicate labels.
    return {{{1, 1, 2}}, {{2, 1, 3}}, {{3, 2, 1}}, {{3, 1, 4}}, {{5, 2, 3}},  {{5, 1, 6}},  {{6, 3, 5}},
            {{7, 3, 1}}, {{8, 2, 7}}, {{1, 3, 8}}, {{2, 1, 3}}, {{9, 2, 10}}, {{10, 3, 10}}};
}

std::vector<cgd::rdf::triple> dense_generated_graph() {
    std::vector<cgd::rdf::triple> data;
    for (uint32_t subject = 1; subject <= 12; ++subject) {
        for (uint32_t edge = 0; edge < 5; ++edge) {
            data.push_back(cgd::rdf::triple{{subject, edge % 3 + 1, (subject * 5 + edge * 7) % 12 + 1}});
        }
    }
    return data;
}

std::vector<cgd::rdf::triple> pseudo_random_graph(uint64_t seed) {
    std::vector<cgd::rdf::triple> data;
    data.reserve(100);
    auto next = [&] {
        seed = seed * 6364136223846793005ULL + 1442695040888963407ULL;
        return seed;
    };
    for (uint32_t edge = 0; edge < 96; ++edge) {
        data.push_back(cgd::rdf::triple{{static_cast<uint32_t>(next() % 24 + 1), static_cast<uint32_t>(next() % 3 + 1),
                                         static_cast<uint32_t>(next() % 24 + 1)}});
    }
    data.insert(data.end(), data.begin(), data.begin() + 4);
    return data;
}

result_type adjacency_oracle(const std::vector<cgd::rdf::triple>& data, const std::string& expression,
                             const cgd::rpq::term& left, const cgd::rpq::term& right) {
    const cgd::rpq::automaton automaton(expression, {{"<p>", 1}, {"<q>", 2}, {"<r>", 3}});
    REQUIRE(automaton.valid());

    std::set<uint64_t> node_domain;
    for (const auto& triple : data) {
        node_domain.insert(triple[0]);
        node_domain.insert(triple[2]);
    }

    std::vector<uint64_t> sources;
    if (left.is_variable) {
        sources.assign(node_domain.begin(), node_domain.end());
    } else if (node_domain.count(left.value) != 0) {
        sources.push_back(left.value);
    }

    result_type answers;
    const bool repeated_variable = left.is_variable && right.is_variable && left.value == right.value;
    for (const auto source : sources) {
        std::deque<oracle_state> pending{{source, automaton.initial_states()}};
        std::unordered_set<oracle_state, oracle_state_hash> visited;
        visited.insert(pending.front());

        while (!pending.empty()) {
            const auto current = pending.front();
            pending.pop_front();

            if (automaton.accepts_forward(current.states) && (right.is_variable || right.value == current.node) &&
                (!repeated_variable || source == current.node)) {
                answers.emplace_back(source, current.node);
            }

            auto advance = [&](uint64_t predicate, uint64_t next_node, bool inverse) {
                for (const auto& label : automaton.labels()) {
                    if (label.graph_predicate != predicate || label.inverse != inverse) {
                        continue;
                    }
                    const auto next_states = automaton.next_forward(current.states, label.automaton_predicate);
                    if (next_states == 0) {
                        continue;
                    }
                    const oracle_state next{next_node, next_states};
                    if (visited.insert(next).second) {
                        pending.push_back(next);
                    }
                }
            };

            // This deliberately scans the source triples rather than using any
            // Ring operation, rank/select primitive, or index_view method.
            for (const auto& triple : data) {
                if (triple[0] == current.node) {
                    advance(triple[1], triple[2], false);
                }
                if (triple[2] == current.node) {
                    advance(triple[1], triple[0], true);
                }
            }
        }
    }
    return normalize(std::move(answers));
}

const std::vector<std::string>& rpq_expressions() {
    static const std::vector<std::string> expressions{"<p>/<q>",  "<p>|<r>",     "(<p>|<q>)*", "<p>/<%q>",
                                                      "<p>|<%q>", "(<p>/<%q>)+", "<r>?/<q>"};
    return expressions;
}

const std::vector<std::pair<cgd::rpq::term, cgd::rpq::term>>& endpoint_bindings() {
    static const auto left_variable = cgd::rpq::term::variable(0);
    static const auto right_variable = cgd::rpq::term::variable(1);
    static const std::vector<std::pair<cgd::rpq::term, cgd::rpq::term>> bindings{
        {left_variable, right_variable},
        {left_variable, left_variable},
        {cgd::rpq::term::constant(1), right_variable},
        {left_variable, cgd::rpq::term::constant(3)},
        {cgd::rpq::term::constant(5), cgd::rpq::term::constant(1)},
        {cgd::rpq::term::constant(42), right_variable},
        {left_variable, cgd::rpq::term::constant(42)},
    };
    return bindings;
}

template <class Index>
void compare_layout_with_oracle(
    const std::vector<cgd::rdf::triple>& data, const std::vector<std::string>& expressions = rpq_expressions(),
    const std::vector<std::pair<cgd::rpq::term, cgd::rpq::term>>& bindings = endpoint_bindings()) {
    auto index_data = data;
    Index index(index_data);

    for (const auto& expression : expressions) {
        cgd::rpq::algorithm<Index> algorithm(index, expression, {{"<p>", 1}, {"<q>", 2}, {"<r>", 3}});
        for (const auto& binding : bindings) {
            INFO("expression: " << expression);
            const auto expected = adjacency_oracle(data, expression, binding.first, binding.second);
            const auto nodewise = algorithm.query(binding.first, binding.second);
            REQUIRE(nodewise.status == cgd::rpq::completion::complete);
            REQUIRE(normalize(nodewise.pairs) == expected);
            compare_session_with_result(algorithm, binding.first, binding.second, cgd::rpq::evaluation::nodewise,
                                        expected);

            if constexpr (cgd::rpq::detail::supports_wavelet_evaluation_v<Index>) {
                cgd::rpq::options selective_options;
                selective_options.strategy = cgd::rpq::evaluation::selective;
                const auto selective = algorithm.query(binding.first, binding.second, selective_options);
                REQUIRE(selective.status == cgd::rpq::completion::complete);
                REQUIRE(normalize(selective.pairs) == expected);
                compare_session_with_result(algorithm, binding.first, binding.second, cgd::rpq::evaluation::selective,
                                            expected);

                if constexpr (cgd::rpq::detail::supports_batched_evaluation_v<Index>) {
                    cgd::rpq::options batched_options;
                    batched_options.strategy = cgd::rpq::evaluation::batched;
                    const auto batched = algorithm.query(binding.first, binding.second, batched_options);
                    REQUIRE(batched.status == cgd::rpq::completion::complete);
                    REQUIRE(normalize(batched.pairs) == expected);
                    compare_session_with_result(algorithm, binding.first, binding.second, cgd::rpq::evaluation::batched,
                                                expected);
                }
            }
        }
    }
}

template <class Index> void compare_layout_subset_with_oracle(const std::vector<cgd::rdf::triple>& data) {
    const std::vector<std::string> expressions{"(<p>|<q>)*", "<p>/<%q>"};
    const std::vector<std::pair<cgd::rpq::term, cgd::rpq::term>> bindings{
        {cgd::rpq::term::constant(1), cgd::rpq::term::variable(1)},
        {cgd::rpq::term::variable(0), cgd::rpq::term::constant(3)},
    };
    compare_layout_with_oracle<Index>(data, expressions, bindings);
}

} // namespace

TEST_CASE("Ring, uRing and CLTJ RPQ answers match an adjacency-list implementation", "[rpq][differential]") {
    const auto data = generated_graph();

    SECTION("Ring") {
        compare_layout_with_oracle<cgd::ring::index<>>(data);
    }
    SECTION("uRing") {
        compare_layout_with_oracle<cgd::ring::unidirectional_index<>>(data);
    }
    SECTION("CLTJ") {
        compare_layout_with_oracle<cgd::cltj::index>(data);
    }
}

TEST_CASE("RPQ answers agree across index variants", "[rpq][differential][layout]") {
    const auto data = generated_graph();

    SECTION("compressed Ring") {
        compare_layout_subset_with_oracle<cgd::ring::compressed_index>(data);
    }
    SECTION("select-backed Ring") {
        compare_layout_subset_with_oracle<cgd::ring::plain_index>(data);
    }
    SECTION("compressed uRing") {
        compare_layout_subset_with_oracle<cgd::ring::compressed_unidirectional_index>(data);
    }
    SECTION("xCLTJ") {
        compare_layout_subset_with_oracle<cgd::cltj::metatrie_index>(data);
    }
    SECTION("uncompressed CLTJ") {
        compare_layout_subset_with_oracle<cgd::cltj::uncompressed_index>(data);
    }
    SECTION("byte Ring") {
        compare_layout_subset_with_oracle<cgd::ring::byte_index>(data);
    }
    SECTION("hybrid Ring") {
        compare_layout_subset_with_oracle<cgd::ring::compressed_byte_index>(data);
    }
    SECTION("byte uRing") {
        compare_layout_subset_with_oracle<cgd::ring::byte_unidirectional_index>(data);
    }
    SECTION("hybrid uRing") {
        compare_layout_subset_with_oracle<cgd::ring::compressed_byte_unidirectional_index>(data);
    }
}

TEST_CASE("wavelet subtree pruning matches an oracle on a dense graph", "[rpq][differential][pruning]") {
    const auto data = dense_generated_graph();
    compare_layout_subset_with_oracle<cgd::ring::index<>>(data);
    compare_layout_subset_with_oracle<cgd::ring::unidirectional_index<>>(data);
    compare_layout_subset_with_oracle<cgd::ring::byte_index>(data);
}

TEST_CASE("uRing batched evaluation matches an oracle on a deterministic random graph",
          "[rpq][differential][batch][random]") {
    SECTION("binary uRing") {
        compare_layout_with_oracle<cgd::ring::unidirectional_index<>>(pseudo_random_graph(1));
    }
    SECTION("byte uRing") {
        compare_layout_with_oracle<cgd::ring::byte_unidirectional_index>(pseudo_random_graph(1));
    }
    SECTION("hybrid uRing") {
        compare_layout_with_oracle<cgd::ring::compressed_byte_unidirectional_index>(pseudo_random_graph(1));
    }
}
