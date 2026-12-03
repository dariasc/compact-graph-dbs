#include <algorithm>
#include <chrono>
#include <cstdint>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include <cgd/cltj/index/compact.hpp>
#include <cgd/query/execution.hpp>
#include <cgd/ring/index.hpp>
#include <cgd/ring/unidirectional_index.hpp>
#include <cgd/rpq/algorithm.hpp>
#include <cgd/rpq/detail/bidirectional_session.hpp>
#include <cgd/rpq/session.hpp>

namespace {

std::vector<cgd::rdf::triple> cycle_graph() {
    return {{{1, 1, 2}}, {{2, 1, 3}}, {{3, 1, 1}}, {{1, 2, 4}}};
}

std::vector<cgd::rdf::triple> branching_graph() {
    return {{{1, 1, 2}}, {{2, 1, 30}}, {{30, 1, 3}}, {{2, 1, 40}}, {{40, 1, 50}}, {{50, 1, 6}}};
}

template <class Session> std::vector<uint64_t> drain(Session& session, cgd::query::execution_context& context) {
    std::vector<uint64_t> values;
    for (auto value = session.next(context); value != 0; value = session.next(context)) {
        values.push_back(value);
    }
    std::sort(values.begin(), values.end());
    return values;
}

template <class Index>
void require_session(Index& index, cgd::rpq::evaluation strategy,
                     cgd::rpq::direction direction = cgd::rpq::direction::forward) {
    cgd::rpq::algorithm<Index> algorithm(index, "(<p>)+", {{"<p>", 1}});
    const auto anchor = direction == cgd::rpq::direction::forward ? 1 : 3;
    cgd::rpq::session<Index> session(algorithm, direction, anchor, strategy);
    cgd::query::execution_context context;

    REQUIRE(session.strategy() == strategy);
    REQUIRE(session.contains(2, context));
    REQUIRE_FALSE(session.complete());
    REQUIRE(drain(session, context) == std::vector<uint64_t>{1, 2, 3});
    REQUIRE(session.complete());

    session.rewind();
    REQUIRE(drain(session, context) == std::vector<uint64_t>{1, 2, 3});
}

} // namespace

TEST_CASE("nodewise RPQ sessions preserve traversal and discovered results", "[rpq][session][incremental]") {
    auto data = cycle_graph();
    cgd::cltj::index index(data);
    cgd::rpq::automaton machine("(<p>)+", {{"<p>", 1}});
    cgd::rpq::session<cgd::cltj::index> session(index, machine, cgd::rpq::direction::forward, 1);
    cgd::query::execution_context context;

    REQUIRE(session.contains(3, context));
    REQUIRE(drain(session, context) == std::vector<uint64_t>{1, 2, 3});

    session.rewind();
    REQUIRE(drain(session, context) == std::vector<uint64_t>{1, 2, 3});
}

TEST_CASE("RPQ sessions share an API across nodewise and wavelet evaluators", "[rpq][session][incremental][wavelet]") {
    auto data = cycle_graph();

    cgd::cltj::index cltj(data);
    require_session(cltj, cgd::rpq::evaluation::nodewise);

    cgd::ring::index<> ring(data);
    require_session(ring, cgd::rpq::evaluation::selective);
    require_session(ring, cgd::rpq::evaluation::selective, cgd::rpq::direction::backward);

    cgd::ring::unidirectional_index<> uring(data);
    require_session(uring, cgd::rpq::evaluation::batched);
    require_session(uring, cgd::rpq::evaluation::batched, cgd::rpq::direction::backward);
}

TEST_CASE("bidirectional RPQ sessions support nodewise and selective evaluation", "[rpq][session][bidirectional]") {
    auto data = cycle_graph();
    cgd::rpq::automaton machine("(<p>)+", {{"<p>", 1}});
    cgd::query::execution_context context;

    cgd::ring::index<> ring(data);
    cgd::rpq::detail::bidirectional_session<cgd::ring::index<>> ring_nodewise(
        ring, machine, cgd::rpq::evaluation::nodewise);
    REQUIRE(ring_nodewise.strategy() == cgd::rpq::evaluation::nodewise);
    REQUIRE(ring_nodewise.contains(1, 3, context));
    REQUIRE(ring_nodewise.contains(1, 2, context));
    REQUIRE_FALSE(ring_nodewise.contains(1, 4, context));

    cgd::rpq::detail::bidirectional_session<cgd::ring::index<>> ring_selective(
        ring, machine, cgd::rpq::evaluation::selective);
    REQUIRE(ring_selective.strategy() == cgd::rpq::evaluation::selective);
    REQUIRE(ring_selective.contains(1, 3, context));
    REQUIRE(ring_selective.contains(1, 2, context));
    REQUIRE_FALSE(ring_selective.contains(1, 4, context));

    cgd::ring::unidirectional_index<> uring(data);
    cgd::rpq::detail::bidirectional_session<cgd::ring::unidirectional_index<>> uring_selective(
        uring, machine, cgd::rpq::evaluation::selective);
    REQUIRE(uring_selective.strategy() == cgd::rpq::evaluation::selective);
    REQUIRE(uring_selective.contains(1, 3, context));
    REQUIRE(uring_selective.contains(1, 2, context));
    REQUIRE_FALSE(uring_selective.contains(1, 4, context));
}

TEST_CASE("bidirectional RPQ sessions handle consecutive queries on branching graphs", "[rpq][session][bidirectional]") {
    cgd::rpq::automaton machine("(<p>)+", {{"<p>", 1}});
    cgd::query::execution_context context;

    auto verify_branching_bidi = [&](auto& bidi) {
        REQUIRE(bidi.contains(1, 3, context));
        REQUIRE(bidi.contains(1, 6, context));
        REQUIRE(bidi.contains(1, 30, context));
        REQUIRE(bidi.contains(1, 50, context));
        REQUIRE(bidi.contains(2, 6, context));
        REQUIRE_FALSE(bidi.contains(1, 999, context));
        REQUIRE_FALSE(bidi.contains(3, 6, context));
        REQUIRE_FALSE(bidi.contains(6, 1, context));
    };

    auto ring_data = branching_graph();
    cgd::ring::index<> ring(ring_data);
    cgd::rpq::detail::bidirectional_session<cgd::ring::index<>> ring_nodewise(
        ring, machine, cgd::rpq::evaluation::nodewise);
    verify_branching_bidi(ring_nodewise);

    cgd::rpq::detail::bidirectional_session<cgd::ring::index<>> ring_selective(
        ring, machine, cgd::rpq::evaluation::selective);
    verify_branching_bidi(ring_selective);

    auto uring_data = branching_graph();
    cgd::ring::unidirectional_index<> uring(uring_data);
    cgd::rpq::detail::bidirectional_session<cgd::ring::unidirectional_index<>> uring_selective(
        uring, machine, cgd::rpq::evaluation::selective);
    verify_branching_bidi(uring_selective);
}

TEST_CASE("RPQ sessions reject evaluators unsupported by their index", "[rpq][session][validation]") {
    auto data = cycle_graph();

    cgd::cltj::index cltj(data);
    cgd::rpq::algorithm<cgd::cltj::index> cltj_algorithm(cltj, "(<p>)+", {{"<p>", 1}});
    REQUIRE_THROWS_AS(cgd::rpq::session<cgd::cltj::index>(cltj_algorithm, cgd::rpq::direction::forward, 1,
                                                          cgd::rpq::evaluation::selective),
                      std::invalid_argument);

    cgd::ring::index<> ring(data);
    cgd::rpq::algorithm<cgd::ring::index<>> ring_algorithm(ring, "(<p>)+", {{"<p>", 1}});
    REQUIRE_THROWS_AS(cgd::rpq::session<cgd::ring::index<>>(ring_algorithm, cgd::rpq::direction::forward, 1,
                                                            cgd::rpq::evaluation::batched),
                      std::invalid_argument);
}

TEST_CASE("RPQ sessions and algorithms share an external deadline", "[rpq][session][deadline]") {
    auto data = cycle_graph();
    cgd::cltj::index index(data);
    cgd::rpq::automaton machine("(<p>)+", {{"<p>", 1}});

    cgd::query::execution_options execution_options;
    execution_options.deadline = cgd::query::execution_options::clock_type::now();
    cgd::query::execution_context context(execution_options);
    cgd::rpq::session<cgd::cltj::index> session(index, machine, cgd::rpq::direction::forward, 1);
    REQUIRE(session.next(context) == 0);
    REQUIRE(context.status() == cgd::query::completion::timed_out);

    cgd::query::execution_context algorithm_context(execution_options);
    cgd::rpq::algorithm<cgd::cltj::index> algorithm(index, "(<p>)+", {{"<p>", 1}});
    cgd::rpq::options options;
    options.context = &algorithm_context;
    const auto result = algorithm.query(cgd::rpq::term::constant(1), cgd::rpq::term::variable(0), options);
    REQUIRE(result.status == cgd::rpq::completion::timed_out);
    REQUIRE(algorithm_context.status() == cgd::query::completion::timed_out);
}
