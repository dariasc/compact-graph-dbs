#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <stdexcept>
#include <utility>
#include <vector>

#include <query/rpq/detail/rpq_wavelet_workspace.hpp>
#include <query/rpq/rpq_algorithm.hpp>

namespace {

using pair_type = std::pair<uint64_t, uint64_t>;
using result_type = std::vector<pair_type>;

std::vector<rdf::spo_triple> path_graph() {
    return {{{1, 1, 2}}, {{2, 1, 3}}, {{3, 1, 1}}, {{1, 2, 4}}, {{4, 1, 3}}, {{1, 1, 2}}};
}

result_type normalize(result_type result) {
    std::sort(result.begin(), result.end());
    result.erase(std::unique(result.begin(), result.end()), result.end());
    return result;
}

template <class Index>
rpq::rpq_result run(const std::string& expression, rpq::rpq_term left, rpq::rpq_term right,
                    rpq::rpq_options options = {}) {
    auto data = path_graph();
    Index index(data);
    rpq::rpq_algorithm<Index> algorithm(index, expression, {{"<p>", 1}, {"<q>", 2}});
    return algorithm.query(left, right, options);
}

} // namespace

TEST_CASE("single-label paths are delegated to BGP evaluation", "[rpq][algorithm][single-label]") {
    auto data = path_graph();
    ring::ring<> index(data);
    rpq::rpq_algorithm<ring::ring<>> algorithm(index, "<p>", {{"<p>", 1}});

    REQUIRE_THROWS_AS(algorithm.query(rpq::rpq_term::variable(0), rpq::rpq_term::variable(1)),
                      rpq::single_label_path_error);
}

TEST_CASE("uRing evaluators enforce result limits and timeouts", "[rpq][algorithm][options]") {
    for (const auto evaluation :
         {rpq::rpq_evaluation::nodewise, rpq::rpq_evaluation::selective, rpq::rpq_evaluation::batched}) {
        CAPTURE(evaluation);

        rpq::rpq_options limited;
        limited.evaluation = evaluation;
        limited.result_limit = 2;
        auto result = run<ring::uring<>>("(<p>|<q>)*", rpq::rpq_term::variable(0), rpq::rpq_term::variable(1), limited);
        REQUIRE(result.pairs.size() == 2);
        REQUIRE(result.completion == rpq::rpq_completion::result_limit_reached);

        rpq::rpq_options timed_out;
        timed_out.evaluation = evaluation;
        timed_out.timeout_seconds = 0;
        result = run<ring::uring<>>("(<p>)+", rpq::rpq_term::constant(1), rpq::rpq_term::variable(0), timed_out);
        REQUIRE(result.pairs.empty());
        REQUIRE(result.completion == rpq::rpq_completion::timed_out);
    }
}

TEST_CASE("RPQ evaluators emit endpoint pairs once", "[rpq][algorithm][result]") {
    for (const auto evaluation :
         {rpq::rpq_evaluation::nodewise, rpq::rpq_evaluation::selective, rpq::rpq_evaluation::batched}) {
        rpq::rpq_options options;
        options.evaluation = evaluation;
        auto result = run<ring::uring<>>("(<p>|<q>)*", rpq::rpq_term::constant(1), rpq::rpq_term::variable(0), options);
        const auto result_count = result.pairs.size();
        REQUIRE(normalize(std::move(result.pairs)).size() == result_count);
    }
}

TEST_CASE("wavelet evaluators preserve masks wider than one byte", "[rpq][wavelet][workspace]") {
    std::vector<rdf::spo_triple> data;
    for (uint32_t node = 1; node <= 8; ++node) {
        data.push_back(rdf::spo_triple{{node, 1, node + 1}});
    }
    ring::uring<> index(data);
    rpq::rpq_algorithm<ring::uring<>> algorithm(index, "<p>/<p>/<p>/<p>/<p>/<p>/<p>/<p>", {{"<p>", 1}});

    for (const auto evaluation : {rpq::rpq_evaluation::selective, rpq::rpq_evaluation::batched}) {
        rpq::rpq_options options;
        options.evaluation = evaluation;
        const auto result = algorithm.query(rpq::rpq_term::constant(1), rpq::rpq_term::variable(0), options);
        REQUIRE(normalize(result.pairs) == result_type{{1, 9}});
    }
}

TEST_CASE("visited subtree masks normalize levels and reset", "[rpq][wavelet][pruning]") {
    rpq::detail::visited_mask_tree tree(7, 100);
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
    rpq::detail::visited_mask_tree tree(level, high_node);

    tree.mark(high_node, 0b001);
    tree.mark(high_node, 0b100);
    REQUIRE(tree.covered(level, (uint64_t{1} << level) + high_node, states));

    tree.reset();
    REQUIRE_FALSE(tree.covered(level, (uint64_t{1} << level) + high_node, states));
}

TEST_CASE("RPQ zero-length answers use the active node domain", "[rpq][algorithm][sparse]") {
    std::vector<rdf::spo_triple> data{{{10, 1, 20}}};
    ring::ring<> index(data);
    rpq::rpq_algorithm<ring::ring<>> algorithm(index, "(<p>)*", {{"<p>", 1}});

    const auto result = algorithm.query(rpq::rpq_term::variable(0), rpq::rpq_term::variable(1));
    REQUIRE(normalize(result.pairs) == result_type{{10, 10}, {10, 20}, {20, 20}});
}

TEST_CASE("CLTJ rejects wavelet evaluation and Ring rejects batched evaluation", "[rpq][algorithm][evaluation]") {
    auto data = path_graph();
    rpq::rpq_options options;

    SECTION("CLTJ does not provide wavelet evaluation") {
        cltj::compact_ltj index(data);
        rpq::rpq_algorithm<cltj::compact_ltj> algorithm(index, "(<p>)+", {{"<p>", 1}});
        options.evaluation = rpq::rpq_evaluation::selective;
        REQUIRE_THROWS_AS(algorithm.query(rpq::rpq_term::constant(1), rpq::rpq_term::variable(0), options),
                          std::invalid_argument);
    }

    SECTION("Ring does not provide batched evaluation") {
        ring::ring<> index(data);
        rpq::rpq_algorithm<ring::ring<>> algorithm(index, "(<p>)+", {{"<p>", 1}});
        options.evaluation = rpq::rpq_evaluation::batched;
        REQUIRE_THROWS_AS(algorithm.query(rpq::rpq_term::constant(1), rpq::rpq_term::variable(0), options),
                          std::invalid_argument);
    }
}

TEST_CASE("selective Ring expansion bypasses irrelevant outgoing predicates", "[rpq][ring][algorithm][selective]") {
    std::vector<rdf::spo_triple> data{{{1, 1, 2}}};
    for (uint32_t target = 3; target <= 102; ++target) {
        data.push_back(rdf::spo_triple{{1, 2, target}});
    }
    ring::ring<> index(data);
    rpq::rpq_algorithm<ring::ring<>> algorithm(index, "(<p>)+", {{"<p>", 1}, {"<q>", 2}});
    rpq::rpq_options options;
    options.evaluation = rpq::rpq_evaluation::selective;

    const auto result = algorithm.query(rpq::rpq_term::constant(1), rpq::rpq_term::variable(0), options);
    REQUIRE(normalize(result.pairs) == result_type{{1, 2}});
}
