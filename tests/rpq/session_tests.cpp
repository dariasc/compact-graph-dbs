#include <algorithm>
#include <chrono>
#include <cstdint>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include <cgd/cltj/index/compact.hpp>
#include <cgd/query/execution.hpp>
#include <cgd/rpq/algorithm.hpp>

namespace {

std::vector<cgd::rdf::triple> cycle_graph() {
    return {{{1, 1, 2}}, {{2, 1, 3}}, {{3, 1, 1}}, {{1, 2, 4}}};
}

std::vector<uint64_t> drain(cgd::rpq::nodewise_session<cgd::cltj::index>& session,
                            cgd::query::execution_context& context) {
    std::vector<uint64_t> values;
    for (auto value = session.next(context); value != 0; value = session.next(context)) {
        values.push_back(value);
    }
    std::sort(values.begin(), values.end());
    return values;
}

} // namespace

TEST_CASE("nodewise RPQ sessions preserve traversal and discovered results", "[rpq][session][incremental]") {
    auto data = cycle_graph();
    cgd::cltj::index index(data);
    cgd::rpq::automaton machine("(<p>)+", {{"<p>", 1}});
    cgd::rpq::nodewise_session<cgd::cltj::index> session(index, machine, cgd::rpq::detail::traversal_direction::forward,
                                                         1);
    cgd::query::execution_context context;

    REQUIRE(session.contains(3, context));
    REQUIRE(drain(session, context) == std::vector<uint64_t>{1, 2, 3});

    session.rewind();
    REQUIRE(drain(session, context) == std::vector<uint64_t>{1, 2, 3});
}

TEST_CASE("RPQ sessions and algorithms share an external deadline", "[rpq][session][deadline]") {
    auto data = cycle_graph();
    cgd::cltj::index index(data);
    cgd::rpq::automaton machine("(<p>)+", {{"<p>", 1}});

    cgd::query::execution_options execution_options;
    execution_options.deadline = cgd::query::execution_options::clock_type::now();
    cgd::query::execution_context context(execution_options);
    cgd::rpq::nodewise_session<cgd::cltj::index> session(index, machine, cgd::rpq::detail::traversal_direction::forward,
                                                         1);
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
