#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <stdexcept>
#include <utility>
#include <vector>

#include <cgd/rpq/detail/wavelet_workspace.hpp>
#include <cgd/rpq/algorithm.hpp>

namespace {

using pair_type = std::pair<uint64_t, uint64_t>;
using result_type = std::vector<pair_type>;

std::vector<cgd::rdf::triple> path_graph() {
    return {{{1, 1, 2}}, {{2, 1, 3}}, {{3, 1, 1}}, {{1, 2, 4}}, {{4, 1, 3}}, {{1, 1, 2}}};
}

result_type normalize(result_type result) {
    std::sort(result.begin(), result.end());
    result.erase(std::unique(result.begin(), result.end()), result.end());
    return result;
}

template <class Index>
cgd::rpq::result run(const std::string& expression, cgd::rpq::term left, cgd::rpq::term right,
                    cgd::rpq::options options = {}) {
    auto data = path_graph();
    Index index(data);
    cgd::rpq::algorithm<Index> algorithm(index, expression, {{"<p>", 1}, {"<q>", 2}});
    return algorithm.query(left, right, options);
}

} // namespace

TEST_CASE("single-label forward and inverse paths are evaluated directly", "[rpq][algorithm][single-label]") {
    auto data = path_graph();
    cgd::ring::index<> index(data);

    cgd::rpq::algorithm<cgd::ring::index<>> fwd(index, "<p>", {{"<p>", 1}});
    const auto fwd_res = fwd.query(cgd::rpq::term::variable(0), cgd::rpq::term::variable(1));
    REQUIRE(normalize(fwd_res.pairs) == result_type{{1, 2}, {2, 3}, {3, 1}, {4, 3}});

    cgd::rpq::algorithm<cgd::ring::index<>> inv(index, "^<p>", {{"<p>", 1}});
    const auto inv_res = inv.query(cgd::rpq::term::constant(2), cgd::rpq::term::variable(0));
    REQUIRE(normalize(inv_res.pairs) == result_type{{2, 1}});

    cgd::rpq::algorithm<cgd::ring::index<>> alt_missing(index, "(<p>|<missing>)", {{"<p>", 1}, {"<missing>", 0}});
    const auto alt_res = alt_missing.query(cgd::rpq::term::variable(0), cgd::rpq::term::variable(1));
    REQUIRE(normalize(alt_res.pairs) == result_type{{1, 2}, {2, 3}, {3, 1}, {4, 3}});
}

TEST_CASE("uRing evaluators enforce result limits and timeouts", "[rpq][algorithm][options]") {
    for (const auto evaluation :
         {cgd::rpq::evaluation::nodewise, cgd::rpq::evaluation::selective, cgd::rpq::evaluation::batched}) {
        CAPTURE(evaluation);

        cgd::rpq::options limited;
        limited.strategy = evaluation;
        limited.result_limit = 2;
        auto result = run<cgd::ring::unidirectional_index<>>("(<p>|<q>)*", cgd::rpq::term::variable(0), cgd::rpq::term::variable(1), limited);
        REQUIRE(result.pairs.size() == 2);
        REQUIRE(result.status == cgd::rpq::completion::result_limit_reached);

        cgd::rpq::options timed_out;
        timed_out.strategy = evaluation;
        timed_out.timeout_seconds = 0;
        result = run<cgd::ring::unidirectional_index<>>("(<p>)+", cgd::rpq::term::constant(1), cgd::rpq::term::variable(0), timed_out);
        REQUIRE(result.pairs.empty());
        REQUIRE(result.status == cgd::rpq::completion::timed_out);
    }
}

TEST_CASE("RPQ evaluators emit endpoint pairs once", "[rpq][algorithm][result]") {
    for (const auto evaluation :
         {cgd::rpq::evaluation::nodewise, cgd::rpq::evaluation::selective, cgd::rpq::evaluation::batched}) {
        cgd::rpq::options options;
        options.strategy = evaluation;
        auto result = run<cgd::ring::unidirectional_index<>>("(<p>|<q>)*", cgd::rpq::term::constant(1), cgd::rpq::term::variable(0), options);
        const auto result_count = result.pairs.size();
        REQUIRE(normalize(std::move(result.pairs)).size() == result_count);
    }
}

TEST_CASE("wavelet evaluators preserve masks wider than one byte", "[rpq][wavelet][workspace]") {
    std::vector<cgd::rdf::triple> data;
    for (uint32_t node = 1; node <= 8; ++node) {
        data.push_back(cgd::rdf::triple{{node, 1, node + 1}});
    }
    cgd::ring::unidirectional_index<> index(data);
    cgd::rpq::algorithm<cgd::ring::unidirectional_index<>> algorithm(index, "<p>/<p>/<p>/<p>/<p>/<p>/<p>/<p>", {{"<p>", 1}});

    for (const auto evaluation : {cgd::rpq::evaluation::selective, cgd::rpq::evaluation::batched}) {
        cgd::rpq::options options;
        options.strategy = evaluation;
        const auto result = algorithm.query(cgd::rpq::term::constant(1), cgd::rpq::term::variable(0), options);
        REQUIRE(normalize(result.pairs) == result_type{{1, 9}});
    }
}

TEST_CASE("visited subtree masks normalize levels and reset", "[rpq][wavelet][pruning]") {
    cgd::rpq::detail::visited_mask_tree tree(7, 100);
    constexpr uint64_t states = 0b101;

    for (uint64_t node = 4; node <= 7; ++node) {
        tree.mark(node, states);
    }
    REQUIRE(tree.covered(3, 3, states));
    REQUIRE_FALSE(tree.covered(3, 2, states));

    tree.reset();
    REQUIRE_FALSE(tree.covered(3, 3, states));
}

TEST_CASE("visited subtree masks support sparse large node domains", "[rpq][wavelet][sparse]") {
    constexpr uint64_t high_node = 350'000'000;
    constexpr uint32_t level = 29;
    constexpr uint64_t states = 0b101;
    cgd::rpq::detail::visited_mask_tree tree(level, high_node);

    tree.mark(high_node, 0b001);
    tree.mark(high_node, 0b100);
    REQUIRE(tree.covered(level, (uint64_t{1} << level) + high_node, states));

    tree.reset();
    REQUIRE_FALSE(tree.covered(level, (uint64_t{1} << level) + high_node, states));
}

TEST_CASE("RPQ zero-length answers use the active node domain", "[rpq][algorithm][sparse]") {
    std::vector<cgd::rdf::triple> data{{{10, 1, 20}}};
    cgd::ring::index<> index(data);
    cgd::rpq::algorithm<cgd::ring::index<>> algorithm(index, "(<p>)*", {{"<p>", 1}});

    const auto result = algorithm.query(cgd::rpq::term::variable(0), cgd::rpq::term::variable(1));
    REQUIRE(normalize(result.pairs) == result_type{{10, 10}, {10, 20}, {20, 20}});
}

TEST_CASE("CLTJ rejects wavelet evaluation and Ring rejects batched evaluation", "[rpq][algorithm][evaluation]") {
    auto data = path_graph();
    cgd::rpq::options options;

    SECTION("CLTJ does not provide wavelet evaluation") {
        cgd::cltj::index index(data);
        cgd::rpq::algorithm<cgd::cltj::index> algorithm(index, "(<p>)+", {{"<p>", 1}});
        options.strategy = cgd::rpq::evaluation::selective;
        REQUIRE_THROWS_AS(algorithm.query(cgd::rpq::term::constant(1), cgd::rpq::term::variable(0), options),
                          std::invalid_argument);
    }

    SECTION("Ring does not provide batched evaluation") {
        cgd::ring::index<> index(data);
        cgd::rpq::algorithm<cgd::ring::index<>> algorithm(index, "(<p>)+", {{"<p>", 1}});
        options.strategy = cgd::rpq::evaluation::batched;
        REQUIRE_THROWS_AS(algorithm.query(cgd::rpq::term::constant(1), cgd::rpq::term::variable(0), options),
                          std::invalid_argument);
    }
}

TEST_CASE("selective Ring expansion bypasses irrelevant outgoing predicates", "[rpq][ring][algorithm][selective]") {
    std::vector<cgd::rdf::triple> data{{{1, 1, 2}}};
    for (uint32_t target = 3; target <= 102; ++target) {
        data.push_back(cgd::rdf::triple{{1, 2, target}});
    }
    cgd::ring::index<> index(data);
    cgd::rpq::algorithm<cgd::ring::index<>> algorithm(index, "(<p>)+", {{"<p>", 1}, {"<q>", 2}});
    cgd::rpq::options options;
    options.strategy = cgd::rpq::evaluation::selective;

    const auto result = algorithm.query(cgd::rpq::term::constant(1), cgd::rpq::term::variable(0), options);
    REQUIRE(normalize(result.pairs) == result_type{{1, 2}});
}

TEST_CASE("unbound RPQ queries select the most restrictive endpoint and filter start nodes",
          "[rpq][algorithm][unbound]") {
    std::vector<cgd::rdf::triple> data;
    // Predicate 1 has 50 subjects leading to node 200
    for (uint32_t s = 1; s <= 50; ++s) {
        data.push_back(cgd::rdf::triple{{s, 1, 200}});
    }
    // Predicate 2 has only 2 objects reachable from node 200
    data.push_back(cgd::rdf::triple{{200, 2, 301}});
    data.push_back(cgd::rdf::triple{{200, 2, 302}});
    // Irrelevant triples with predicate 3
    for (uint32_t i = 1; i <= 50; ++i) {
        data.push_back(cgd::rdf::triple{{i + 500, 3, i + 600}});
    }

    result_type expected;
    for (uint32_t s = 1; s <= 50; ++s) {
        expected.emplace_back(s, 301);
        expected.emplace_back(s, 302);
    }
    std::sort(expected.begin(), expected.end());

    SECTION("CLTJ chooses backward endpoint and filters via trie") {
        cgd::cltj::index index(data);
        cgd::rpq::algorithm<cgd::cltj::index> algorithm(index, "<p>/<q>", {{"<p>", 1}, {"<q>", 2}, {"<r>", 3}});
        const auto result = algorithm.query(cgd::rpq::term::variable(0), cgd::rpq::term::variable(1));
        REQUIRE(normalize(result.pairs) == expected);
    }

    SECTION("Ring chooses backward endpoint") {
        cgd::ring::index<> index(data);
        cgd::rpq::algorithm<cgd::ring::index<>> algorithm(index, "<p>/<q>", {{"<p>", 1}, {"<q>", 2}, {"<r>", 3}});
        const auto result = algorithm.query(cgd::rpq::term::variable(0), cgd::rpq::term::variable(1));
        REQUIRE(normalize(result.pairs) == expected);
    }

    SECTION("Unbound query short-circuits when boundary predicate has zero matches") {
        cgd::cltj::index index(data);
        cgd::rpq::algorithm<cgd::cltj::index> algorithm(index, "<p>/<unknown>", {{"<p>", 1}, {"<unknown>", 99}});
        const auto result = algorithm.query(cgd::rpq::term::variable(0), cgd::rpq::term::variable(1));
        REQUIRE(result.pairs.empty());
        REQUIRE(result.status == cgd::rpq::completion::complete);
    }

    SECTION("Repeated variable with backward endpoint evaluation") {
        // Cycle: 10 -> 20 -> 10, plus many incoming edges into 10 on predicate 1
        std::vector<cgd::rdf::triple> cycle_data;
        for (uint32_t s = 1; s <= 30; ++s) {
            cycle_data.push_back(cgd::rdf::triple{{s, 1, 10}});
        }
        cycle_data.push_back(cgd::rdf::triple{{10, 1, 20}});
        cycle_data.push_back(cgd::rdf::triple{{20, 2, 10}}); // only 1 triple with predicate 2

        cgd::cltj::index index(cycle_data);
        cgd::rpq::algorithm<cgd::cltj::index> algorithm(index, "<p>/<q>", {{"<p>", 1}, {"<q>", 2}});
        const auto var = cgd::rpq::term::variable(0);
        const auto result = algorithm.query(var, var);
        REQUIRE(normalize(result.pairs) == result_type{{10, 10}});
    }
}
