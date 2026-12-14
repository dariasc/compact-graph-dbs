#include <algorithm>
#include <chrono>
#include <cstdint>
#include <utility>
#include <variant>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include <cgd/cltj/index/compact.hpp>
#include <cgd/cltj/query/iterator.hpp>
#include <cgd/crpq.hpp>
#include <cgd/crpq/detail/path_cursor.hpp>
#include <cgd/ltj/algorithm.hpp>
#include <cgd/ltj/traits.hpp>
#include <cgd/ltj/veo/adaptive.hpp>
#include <cgd/ring/index.hpp>
#include <cgd/ring/query/iterator.hpp>
#include <cgd/ring/query/unidirectional_iterator.hpp>
#include <cgd/ring/unidirectional_index.hpp>

namespace {

using index_type = cgd::cltj::index;
using iterator_type = cgd::cltj::iterator<index_type, uint8_t, uint64_t>;
using algorithm_type = cgd::crpq::algorithm<index_type, iterator_type>;
using tuple_type = algorithm_type::tuple_type;

class result_sink {
  public:
    std::vector<tuple_type> tuples;

    void add(const tuple_type& tuple) {
        tuples.push_back(tuple);
    }

    std::size_t size() const {
        return tuples.size();
    }
};

cgd::ltj::term_pattern variable(uint64_t id) {
    return {id, true};
}

cgd::ltj::term_pattern constant(uint64_t id) {
    return {id, false};
}

cgd::ltj::triple_pattern triple(cgd::ltj::term_pattern subject, uint64_t predicate, cgd::ltj::term_pattern object) {
    return {subject, constant(predicate), object};
}

std::vector<cgd::rdf::triple> graph() {
    return {
        {{1, 2, 10}}, {{2, 2, 20}}, {{3, 2, 30}}, {{10, 1, 11}}, {{11, 1, 12}}, {{20, 1, 21}},
    };
}

std::vector<tuple_type> normalize(std::vector<tuple_type> tuples) {
    for (auto& tuple : tuples) {
        std::sort(tuple.begin(), tuple.end());
    }
    std::sort(tuples.begin(), tuples.end());
    return tuples;
}

} // namespace

TEST_CASE("compiled CRPQs lower directed single-label paths", "[crpq][compile]") {
    cgd::crpq::query source{
        cgd::crpq::path_pattern{variable(0), "<p>", variable(1)},
        cgd::crpq::path_pattern{variable(2), "^<q>", variable(3)},
    };

    cgd::crpq::compiled_query plan(source, {{"<p>", 1}, {"<q>", 2}});
    REQUIRE(plan.patterns().size() == 2);

    const auto& forward = std::get<cgd::ltj::triple_pattern>(plan.patterns()[0]);
    REQUIRE(forward.term_s.value == 0);
    REQUIRE(forward.term_p.value == 1);
    REQUIRE(forward.term_o.value == 1);

    const auto& inverse = std::get<cgd::ltj::triple_pattern>(plan.patterns()[1]);
    REQUIRE(inverse.term_s.value == 3);
    REQUIRE(inverse.term_p.value == 2);
    REQUIRE(inverse.term_o.value == 2);
}

TEST_CASE("CRPQ joins invoke an RPQ after its shared endpoint is bound", "[crpq][join][path]") {
    auto data = graph();
    index_type index(data);
    cgd::crpq::query source{
        triple(variable(0), 2, variable(1)),
        cgd::crpq::path_pattern{variable(1), "(<p>)+", variable(2)},
    };

    algorithm_type algorithm(source, index, {{"<p>", 1}, {"<q>", 2}});
    result_sink results;
    REQUIRE(algorithm.join(results) == cgd::query::completion::complete);

    const std::vector<tuple_type> expected{
        {{0, 1}, {1, 10}, {2, 11}},
        {{0, 1}, {1, 10}, {2, 12}},
        {{0, 2}, {1, 20}, {2, 21}},
    };
    REQUIRE(normalize(std::move(results.tuples)) == expected);

    result_sink limited_results;
    REQUIRE(algorithm.join(limited_results, 1) == cgd::query::completion::result_limit_reached);
    REQUIRE(limited_results.tuples.size() == 1);

    result_sink results_after_limit;
    algorithm.join(results_after_limit);
    REQUIRE(normalize(std::move(results_after_limit.tuples)) == expected);
}

TEST_CASE("CRPQ path scheduling can be lazy or eager", "[crpq][join][path][scheduling]") {
    auto data = graph();
    index_type index(data);
    cgd::crpq::query source{
        triple(variable(0), 2, variable(1)),
        cgd::crpq::path_pattern{variable(1), "(<p>)+", variable(2)},
    };

    algorithm_type streaming(source, index, {{"<p>", 1}}, cgd::crpq::execution_strategy::streaming);
    algorithm_type table_join(source, index, {{"<p>", 1}}, cgd::crpq::execution_strategy::table_join);
    result_sink streaming_results;
    result_sink table_results;
    streaming.join(streaming_results);
    table_join.join(table_results);
    REQUIRE(normalize(std::move(streaming_results.tuples)) == normalize(std::move(table_results.tuples)));
}

TEST_CASE("path predicate guards prune invalid start nodes and check deadlines", "[crpq][path][scheduling]") {
    auto data = graph();
    index_type index(data);
    const cgd::crpq::query source{
        cgd::crpq::path_pattern{variable(0), "(<p>)+", variable(1)},
    };

    const auto make_cursor = [&] {
        cgd::crpq::compiled_query plan(source, {{"<p>", 1}});
        auto pattern = std::move(std::get<cgd::crpq::compiled_path_pattern>(plan.patterns().front()));
        return cgd::crpq::detail::path_cursor<index_type>(std::move(pattern), index,
                                                          cgd::rpq::evaluation::nodewise);
    };
    const auto expired_context = [] {
        cgd::query::execution_options options;
        options.deadline = cgd::query::execution_options::clock_type::now();
        return cgd::query::execution_context(options);
    };

    auto cursor = make_cursor();
    cgd::query::execution_context normal_context;
    // Node 1 has no outgoing predicate 1 edge -> pruned by predicate guard
    REQUIRE_FALSE(cursor.supports(0, 1, normal_context));

    // Node 10 has outgoing predicate 1 edge -> accepted by predicate guard
    REQUIRE(cursor.supports(0, 10, normal_context));

    // When bound to node 10, reachability on opposite endpoint checks deadline
    cursor.down(0, 10);
    auto timed_out_context = expired_context();
    REQUIRE_FALSE(cursor.supports(1, 11, timed_out_context));
    REQUIRE(timed_out_context.status() == cgd::query::completion::timed_out);
}

TEST_CASE("CRPQ deadlines propagate through the complete execution", "[crpq][join][deadline]") {
    auto data = graph();
    index_type index(data);
    cgd::crpq::query source{
        triple(variable(0), 2, variable(1)),
        cgd::crpq::path_pattern{variable(1), "(<p>)+", variable(2)},
    };
    algorithm_type algorithm(source, index, {{"<p>", 1}, {"<q>", 2}});

    cgd::query::execution_options options;
    options.deadline = cgd::query::execution_options::clock_type::now();
    result_sink results;
    REQUIRE(algorithm.join(results, options) == cgd::query::completion::timed_out);
    REQUIRE(results.tuples.empty());
}

TEST_CASE("initial CRPQ ordering uses the triple VEO before path-only variables", "[crpq][join][ordering]") {
    auto data = graph();
    index_type index(data);
    cgd::crpq::query source{
        cgd::crpq::path_pattern{variable(2), "(<p>)*", variable(3)},
        triple(variable(0), 2, variable(1)),
        triple(variable(1), 1, variable(2)),
    };
    algorithm_type algorithm(source, index, {{"<p>", 1}, {"<q>", 2}});

    result_sink results;
    algorithm.join(results, 1);
    REQUIRE(results.tuples.size() == 1);
    REQUIRE(results.tuples.front()[0].first == 1);
    REQUIRE(results.tuples.front()[3].first == 3);
}

TEST_CASE("empty triple constraints short-circuit CRPQ execution", "[crpq][join][empty]") {
    auto data = graph();
    index_type index(data);
    cgd::crpq::query source{triple(variable(0), 99, variable(1))};
    algorithm_type algorithm(source, index, {{"<p>", 1}});

    result_sink results;
    REQUIRE(algorithm.join(results) == cgd::query::completion::complete);
    REQUIRE(results.tuples.empty());
}

TEST_CASE("compiled CRPQs can be consumed directly", "[crpq][compile][join]") {
    auto data = graph();
    index_type index(data);
    cgd::crpq::query source{triple(variable(0), 2, variable(1))};
    cgd::crpq::compiled_query plan(source, {{"<q>", 2}});

    algorithm_type algorithm(std::move(plan), index);
    result_sink results;
    algorithm.join(results);

    const std::vector<tuple_type> expected{
        {{0, 1}, {1, 10}},
        {{0, 2}, {1, 20}},
        {{0, 3}, {1, 30}},
    };
    REQUIRE(normalize(std::move(results.tuples)) == expected);
}

TEST_CASE("triple-only CRPQs agree with LTJ", "[crpq][join][differential]") {
    auto data = graph();
    index_type index(data);
    std::vector<cgd::ltj::triple_pattern> triples{
        triple(variable(0), 2, variable(1)),
        triple(variable(1), 1, variable(2)),
    };
    cgd::crpq::query source{triples[0], triples[1]};

    algorithm_type crpq_algorithm(source, index, {{"<p>", 1}, {"<q>", 2}});
    result_sink crpq_results;
    crpq_algorithm.join(crpq_results);

    using ordering_type = cgd::ltj::veo::adaptive<iterator_type, cgd::ltj::util::trait_size>;
    cgd::ltj::algorithm<iterator_type, ordering_type> ltj_algorithm(&triples, &index);
    result_sink ltj_results;
    ltj_algorithm.join(ltj_results);

    REQUIRE(normalize(std::move(crpq_results.tuples)) == normalize(std::move(ltj_results.tuples)));
}

TEST_CASE("mixed CRPQs use the same executor with Ring indexes", "[crpq][join][ring]") {
    auto data = graph();
    cgd::ring::index<> index(data);
    using ring_index_type = cgd::ring::index<>;
    using ring_iterator_type = cgd::ring::iterator<ring_index_type, uint8_t, uint64_t>;
    using ring_algorithm_type = cgd::crpq::algorithm<ring_index_type, ring_iterator_type>;

    cgd::crpq::query source{
        triple(variable(0), 2, variable(1)),
        cgd::crpq::path_pattern{variable(1), "(<p>)+", variable(2)},
    };
    ring_algorithm_type algorithm(source, index, {{"<p>", 1}, {"<q>", 2}});

    class ring_result_sink {
      public:
        std::vector<ring_algorithm_type::tuple_type> tuples;
        void add(const ring_algorithm_type::tuple_type& tuple) {
            tuples.push_back(tuple);
        }
        std::size_t size() const {
            return tuples.size();
        }
    } results;
    algorithm.join(results);

    const std::vector<ring_algorithm_type::tuple_type> expected{
        {{0, 1}, {1, 10}, {2, 11}},
        {{0, 1}, {1, 10}, {2, 12}},
        {{0, 2}, {1, 20}, {2, 21}},
    };
    REQUIRE(normalize(std::move(results.tuples)) == expected);
}

TEST_CASE("mixed CRPQs support incremental wavelet RPQ sessions", "[crpq][join][ring][wavelet]") {
    auto data = graph();
    const cgd::crpq::query source{
        triple(variable(0), 2, variable(1)),
        cgd::crpq::path_pattern{variable(1), "(<p>)+", variable(2)},
    };
    const std::vector<tuple_type> expected{
        {{0, 1}, {1, 10}, {2, 11}},
        {{0, 1}, {1, 10}, {2, 12}},
        {{0, 2}, {1, 20}, {2, 21}},
    };

    SECTION("selective Ring traversal") {
        using wavelet_index_type = cgd::ring::index<>;
        using wavelet_iterator_type = cgd::ring::iterator<wavelet_index_type, uint8_t, uint64_t>;
        using wavelet_algorithm_type = cgd::crpq::algorithm<wavelet_index_type, wavelet_iterator_type>;
        wavelet_index_type index(data);
        wavelet_algorithm_type algorithm(source, index, {{"<p>", 1}}, cgd::crpq::execution_strategy::streaming,
                                         cgd::rpq::evaluation::selective);
        result_sink results;
        algorithm.join(results);
        REQUIRE(normalize(std::move(results.tuples)) == expected);
    }

    SECTION("batched uRing traversal") {
        using wavelet_index_type = cgd::ring::unidirectional_index<>;
        using wavelet_iterator_type = cgd::ring::unidirectional_iterator<wavelet_index_type, uint8_t, uint64_t>;
        using wavelet_algorithm_type = cgd::crpq::algorithm<wavelet_index_type, wavelet_iterator_type>;
        wavelet_index_type index(data);
        wavelet_algorithm_type algorithm(source, index, {{"<p>", 1}}, cgd::crpq::execution_strategy::streaming,
                                         cgd::rpq::evaluation::batched);
        result_sink results;
        algorithm.join(results);
        REQUIRE(normalize(std::move(results.tuples)) == expected);
    }
}

TEST_CASE("ground path atoms filter the rest of a CRPQ", "[crpq][join][ground]") {
    auto data = graph();
    index_type index(data);

    SECTION("matching ground path") {
        cgd::crpq::query source{
            triple(variable(0), 2, variable(1)),
            cgd::crpq::path_pattern{constant(10), "(<p>)+", constant(12)},
        };
        algorithm_type algorithm(source, index, {{"<p>", 1}, {"<q>", 2}});
        result_sink results;
        algorithm.join(results);
        REQUIRE(results.tuples.size() == 3);
    }

    SECTION("non-matching ground path") {
        cgd::crpq::query source{
            triple(variable(0), 2, variable(1)),
            cgd::crpq::path_pattern{constant(10), "(<p>)+", constant(21)},
        };
        algorithm_type algorithm(source, index, {{"<p>", 1}, {"<q>", 2}});
        result_sink results;
        algorithm.join(results);
        REQUIRE(results.tuples.empty());
    }
}

TEST_CASE("repeated path endpoints preserve equality", "[crpq][join][path][repeated-variable]") {
    auto data = graph();
    index_type index(data);
    cgd::crpq::query source{
        cgd::crpq::path_pattern{variable(0), "(<p>)*", variable(0)},
    };

    algorithm_type algorithm(source, index, {{"<p>", 1}});
    result_sink results;
    algorithm.join(results);

    REQUIRE(results.tuples.size() == 9);
    for (const auto& tuple : results.tuples) {
        REQUIRE(tuple.size() == 1);
    }
}

TEST_CASE("CRPQ compilation rejects dictionary-mismatched repeated variables and keeps S==O in LTJ",
          "[crpq][compile][validation]") {
    cgd::ltj::triple_pattern sp;
    sp.var_s(0);
    sp.var_p(0);
    sp.const_o(1);
    cgd::crpq::query repeated_sp{sp};
    REQUIRE_THROWS_AS(cgd::crpq::compiled_query(repeated_sp, {{"<p>", 1}}), std::invalid_argument);

    cgd::ltj::triple_pattern po;
    po.const_s(1);
    po.var_p(0);
    po.var_o(0);
    cgd::crpq::query repeated_po{po};
    REQUIRE_THROWS_AS(cgd::crpq::compiled_query(repeated_po, {{"<p>", 1}}), std::invalid_argument);

    cgd::ltj::triple_pattern all;
    all.var_s(0);
    all.var_p(0);
    all.var_o(0);
    cgd::crpq::query repeated_all{all};
    REQUIRE_THROWS_AS(cgd::crpq::compiled_query(repeated_all, {{"<p>", 1}}), std::invalid_argument);

    cgd::crpq::query repeated_so{triple(variable(0), 1, variable(0))};
    const cgd::crpq::compiled_query compiled_so(repeated_so, {{"<p>", 1}});
    REQUIRE(compiled_so.patterns().size() == 1);
    REQUIRE(std::holds_alternative<cgd::ltj::triple_pattern>(compiled_so.patterns().front()));

    cgd::crpq::query repeated_single_label{
        cgd::crpq::path_pattern{variable(0), "<p>", variable(0)},
    };
    const cgd::crpq::compiled_query compiled_self_loop(repeated_single_label, {{"<p>", 1}});
    REQUIRE(compiled_self_loop.patterns().size() == 1);
    REQUIRE(std::holds_alternative<cgd::ltj::triple_pattern>(compiled_self_loop.patterns().front()));
}

TEST_CASE("bidirectional reachability agrees with unidirectional reachability", "[crpq][join][bidirectional]") {
    auto data = graph();
    index_type index(data);

    SECTION("constant target path filter") {
        cgd::crpq::query source{
            triple(variable(0), 2, variable(1)),
            cgd::crpq::path_pattern{variable(1), "(<p>)+", constant(12)},
        };

        algorithm_type uni_algo(source, index, {{"<p>", 1}, {"<q>", 2}}, cgd::crpq::execution_strategy::streaming,
                                cgd::rpq::evaluation::nodewise, cgd::rpq::reachability_mode::unidirectional);
        result_sink uni_results;
        uni_algo.join(uni_results);

        algorithm_type bidi_algo(source, index, {{"<p>", 1}, {"<q>", 2}}, cgd::crpq::execution_strategy::streaming,
                                 cgd::rpq::evaluation::nodewise, cgd::rpq::reachability_mode::bidirectional);
        result_sink bidi_results;
        bidi_algo.join(bidi_results);

        REQUIRE_FALSE(uni_results.tuples.empty());
        REQUIRE(normalize(std::move(bidi_results.tuples)) == normalize(std::move(uni_results.tuples)));
    }

    SECTION("two-variable bound path filter") {
        cgd::crpq::query source{
            triple(variable(0), 2, variable(1)),
            triple(variable(0), 2, variable(2)),
            cgd::crpq::path_pattern{variable(1), "(<p>)+", variable(2)},
        };

        algorithm_type uni_algo(source, index, {{"<p>", 1}, {"<q>", 2}}, cgd::crpq::execution_strategy::streaming,
                                cgd::rpq::evaluation::nodewise, cgd::rpq::reachability_mode::unidirectional);
        result_sink uni_results;
        uni_algo.join(uni_results);

        algorithm_type bidi_algo(source, index, {{"<p>", 1}, {"<q>", 2}}, cgd::crpq::execution_strategy::streaming,
                                 cgd::rpq::evaluation::nodewise, cgd::rpq::reachability_mode::bidirectional);
        result_sink bidi_results;
        bidi_algo.join(bidi_results);

        REQUIRE(normalize(std::move(bidi_results.tuples)) == normalize(std::move(uni_results.tuples)));
    }

    SECTION("unreachable target in bidirectional mode") {
        cgd::crpq::query source{
            triple(variable(0), 2, variable(1)),
            cgd::crpq::path_pattern{variable(1), "(<p>)+", constant(999)},
        };

        algorithm_type bidi_algo(source, index, {{"<p>", 1}, {"<q>", 2}}, cgd::crpq::execution_strategy::streaming,
                                 cgd::rpq::evaluation::nodewise, cgd::rpq::reachability_mode::bidirectional);
        result_sink bidi_results;
        bidi_algo.join(bidi_results);

        REQUIRE(bidi_results.tuples.empty());
    }

    SECTION("selective bidirectional reachability on Ring and uRing") {
        cgd::crpq::query source{
            triple(variable(0), 2, variable(1)),
            cgd::crpq::path_pattern{variable(1), "(<p>)+", constant(12)},
        };

        using ring_index_t = cgd::ring::index<>;
        using ring_iter_t = cgd::ring::iterator<ring_index_t, uint8_t, uint64_t>;
        using ring_algo_t = cgd::crpq::algorithm<ring_index_t, ring_iter_t>;
        ring_index_t ring(data);

        ring_algo_t ring_algo(source, ring, {{"<p>", 1}, {"<q>", 2}}, cgd::crpq::execution_strategy::streaming,
                              cgd::rpq::evaluation::selective, cgd::rpq::reachability_mode::bidirectional);
        result_sink ring_results;
        ring_algo.join(ring_results);
        REQUIRE_FALSE(ring_results.tuples.empty());

        using uring_index_t = cgd::ring::unidirectional_index<>;
        using uring_iter_t = cgd::ring::unidirectional_iterator<uring_index_t, uint8_t, uint64_t>;
        using uring_algo_t = cgd::crpq::algorithm<uring_index_t, uring_iter_t>;
        uring_index_t uring(data);

        uring_algo_t uring_algo(source, uring, {{"<p>", 1}, {"<q>", 2}}, cgd::crpq::execution_strategy::streaming,
                                cgd::rpq::evaluation::selective, cgd::rpq::reachability_mode::bidirectional);
        result_sink uring_results;
        uring_algo.join(uring_results);
        REQUIRE(normalize(std::move(uring_results.tuples)) == normalize(std::move(ring_results.tuples)));
    }

    SECTION("q120 reproduction test") {
        std::vector<cgd::rdf::triple> data;
        data.push_back({{201, 2, 200}});
        data.push_back({{202, 2, 201}});
        data.push_back({{300, 2, 301}});

        data.push_back({{200, 3, 2000}});
        data.push_back({{201, 3, 2001}});
        data.push_back({{202, 3, 2002}});
        data.push_back({{300, 3, 3000}});

        uint32_t id = 10;
        for (uint32_t x3 : {200U, 201U, 202U, 300U}) {
            for (int i = 0; i < 3; ++i) {
                uint32_t x2 = id++;
                data.push_back({{x2, 2, x3}});
                data.push_back({{x2, 3, x2 * 10}});
                for (int j = 0; j < 3; ++j) {
                    uint32_t x1 = id++;
                    data.push_back({{x1, 1, 100}});
                    data.push_back({{x1, 2, x2}});
                    data.push_back({{x1, 3, x1 * 10}});
                }
            }
        }

        index_type custom_index(data);

        cgd::ltj::term_pattern v0{0, true}, v1{1, true}, v2{2, true}, v3{3, true}, v4{4, true}, v5{5, true};
        cgd::ltj::term_pattern c100{100, false}, c200{200, false};
        cgd::ltj::term_pattern p1{1, false}, p2{2, false}, p3{3, false};

        cgd::crpq::query query_def{cgd::ltj::triple_pattern{v0, p1, c100},     cgd::ltj::triple_pattern{v0, p2, v1},
                                   cgd::ltj::triple_pattern{v1, p2, v2},       cgd::ltj::triple_pattern{v0, p3, v3},
                                   cgd::ltj::triple_pattern{v1, p3, v4},       cgd::ltj::triple_pattern{v2, p3, v5},
                                   cgd::crpq::path_pattern{v2, "(<p>)*", c200}};

        algorithm_type uni_algo(query_def, custom_index, {{"<p>", 2}}, cgd::crpq::execution_strategy::streaming,
                                cgd::rpq::evaluation::nodewise, cgd::rpq::reachability_mode::unidirectional);
        result_sink uni_results;
        uni_algo.join(uni_results);

        algorithm_type bidi_algo(query_def, custom_index, {{"<p>", 2}}, cgd::crpq::execution_strategy::streaming,
                                 cgd::rpq::evaluation::nodewise, cgd::rpq::reachability_mode::bidirectional);
        result_sink bidi_results;
        bidi_algo.join(bidi_results);

        REQUIRE(uni_results.tuples.size() == 27);
        REQUIRE(bidi_results.tuples.size() == uni_results.tuples.size());
    }
}

TEST_CASE("anchored path producer inversion prioritizes selective path over large triple", "[crpq][join][path]") {
    std::vector<cgd::rdf::triple> data;
    for (uint32_t i = 1; i <= 100; ++i) {
        data.push_back({{i, 2, i * 10}});
    }
    data.push_back({{5, 1, 6}});
    data.push_back({{6, 1, 7}});
    data.push_back({{5, 3, 500}});
    data.push_back({{6, 3, 600}});
    data.push_back({{8, 3, 800}});

    index_type index(data);

    SECTION("backward anchored path: ?0 (<p>)+ 7 with default chunked micro-batching") {
        cgd::crpq::query source{
            triple(variable(0), 2, variable(1)),
            cgd::crpq::path_pattern{variable(0), "(<p>)+", constant(7)},
        };

        algorithm_type algorithm(source, index, {{"<p>", 1}});
        result_sink results;
        REQUIRE(algorithm.join(results) == cgd::query::completion::complete);

        const std::vector<tuple_type> expected{
            {{0, 5}, {1, 50}},
            {{0, 6}, {1, 60}},
        };
        REQUIRE(normalize(std::move(results.tuples)) == expected);
    }

    SECTION("forward anchored path: 5 (<p>)+ ?0 with streaming producer") {
        cgd::crpq::query source{
            triple(variable(0), 2, variable(1)),
            cgd::crpq::path_pattern{constant(5), "(<p>)+", variable(0)},
        };

        algorithm_type algorithm(source, index, {{"<p>", 1}});
        result_sink results;
        REQUIRE(algorithm.join(results) == cgd::query::completion::complete);

        const std::vector<tuple_type> expected{
            {{0, 6}, {1, 60}},
            {{0, 7}, {1, 70}},
        };
        REQUIRE(normalize(std::move(results.tuples)) == expected);
    }

    SECTION("early termination with limit = 1 under streaming producer") {
        cgd::crpq::query source{
            triple(variable(0), 2, variable(1)),
            cgd::crpq::path_pattern{constant(5), "(<p>)+", variable(0)},
        };

        algorithm_type algorithm(source, index, {{"<p>", 1}});
        result_sink results;
        REQUIRE(algorithm.join(results, 1) == cgd::query::completion::result_limit_reached);
        REQUIRE(results.tuples.size() == 1);
        const auto& tuple = results.tuples.front();
        bool valid_tuple = (tuple == tuple_type{{0, 6}, {1, 60}} || tuple == tuple_type{{0, 7}, {1, 70}});
        REQUIRE(valid_tuple);
    }

    SECTION("selective triple pattern remains producer while path acts as filter") {
        cgd::crpq::query source{
            triple(variable(0), 3, variable(1)),
            cgd::crpq::path_pattern{constant(5), "(<p>)+", variable(0)},
        };

        algorithm_type algorithm(source, index, {{"<p>", 1}});
        result_sink results;
        REQUIRE(algorithm.join(results) == cgd::query::completion::complete);

        const std::vector<tuple_type> expected{
            {{0, 6}, {1, 600}},
        };
        REQUIRE(normalize(std::move(results.tuples)) == expected);
    }

    SECTION("anchored path correctly replays across outer loop bindings") {
        cgd::crpq::query source{
            triple(variable(1), 3, variable(2)),
            cgd::crpq::path_pattern{constant(5), "(<p>)+", variable(0)},
        };

        algorithm_type algorithm(source, index, {{"<p>", 1}});
        result_sink results;
        REQUIRE(algorithm.join(results) == cgd::query::completion::complete);
        REQUIRE(results.tuples.size() == 6);

        std::vector<tuple_type> expected{
            {{0, 6}, {1, 5}, {2, 500}}, {{0, 7}, {1, 5}, {2, 500}}, {{0, 6}, {1, 6}, {2, 600}},
            {{0, 7}, {1, 6}, {2, 600}}, {{0, 6}, {1, 8}, {2, 800}}, {{0, 7}, {1, 8}, {2, 800}},
        };
        REQUIRE(normalize(std::move(results.tuples)) == normalize(expected));
    }
}

TEST_CASE("unified CRPQ adaptive VEO supports dynamic reweighting and pluggable policies", "[crpq][veo][adaptive]") {
    auto data = graph();
    index_type index(data);
    cgd::crpq::query source{
        cgd::crpq::path_pattern{variable(2), "(<p>)*", variable(3)},
        triple(variable(0), 2, variable(1)),
        triple(variable(1), 1, variable(2)),
    };

    using adaptive_algo = cgd::crpq::algorithm<index_type, iterator_type, cgd::crpq::veo::adaptive<index_type, iterator_type>>;
    using simple_algo = cgd::crpq::algorithm<index_type, iterator_type, cgd::crpq::veo::simple<index_type, iterator_type>>;
    using fixed_algo = cgd::crpq::algorithm<index_type, iterator_type, cgd::crpq::detail::fixed_ordering<uint8_t>>;

    result_sink res_adaptive;
    result_sink res_simple;
    result_sink res_fixed;

    adaptive_algo algo_adaptive(source, index, {{"<p>", 1}, {"<q>", 2}});
    simple_algo algo_simple(source, index, {{"<p>", 1}, {"<q>", 2}});
    fixed_algo algo_fixed(source, index, {{"<p>", 1}, {"<q>", 2}});

    algo_adaptive.join(res_adaptive);
    algo_simple.join(res_simple);
    algo_fixed.join(res_fixed);

    REQUIRE(res_adaptive.tuples.size() == 3);
    REQUIRE(normalize(res_adaptive.tuples) == normalize(res_simple.tuples));
    REQUIRE(normalize(res_adaptive.tuples) == normalize(res_fixed.tuples));
}

TEST_CASE("CRPQ adaptive VEO prioritizes selective anchored paths over dense triples (Q341 pattern)", "[crpq][veo][selectivity]") {
    // Construct graph:
    // Predicate 1 (dense): ?x1 P1 ?x2 with 200 subjects connected to many objects.
    // Predicate 2 (path): 500 P2 501, 501 P2 502, 502 P2 999 (target anchor 999).
    // Only node 500 is in both P1 and the path reaching 999.
    std::vector<cgd::rdf::triple> data;
    for (uint64_t i = 1; i <= 200; ++i) {
        data.push_back({{static_cast<unsigned int>(i), 1, static_cast<unsigned int>(i * 10)}});
    }
    // Connect node 50 to path start
    data.push_back({{50, 1, 500}});
    // Path: 500 -> 501 -> 502 -> 999
    data.push_back({{500, 2, 501}});
    data.push_back({{501, 2, 502}});
    data.push_back({{502, 2, 999}});

    index_type index(data);

    // Query: ?x1 P1 ?x2 . ?x2 (P2)+ 999
    cgd::crpq::query source{
        triple(variable(1), 1, variable(2)),
        cgd::crpq::path_pattern{variable(2), "(<p2>)+", constant(999)},
    };

    algorithm_type algorithm(source, index, {{"<p1>", 1}, {"<p2>", 2}});
    result_sink results;
    algorithm.join(results);

    REQUIRE(results.tuples.size() == 1);
    const std::vector<tuple_type> expected{
        {{1, 50}, {2, 500}},
    };
    REQUIRE(normalize(std::move(results.tuples)) == expected);
}

TEST_CASE("CRPQ table join variant (compact 2-bitvector CSR) agrees with streaming evaluation", "[crpq][table_join]") {
    auto data = graph();
    index_type index(data);

    SECTION("joined path atom") {
        cgd::crpq::query source{
            triple(variable(0), 2, variable(1)),
            cgd::crpq::path_pattern{variable(1), "(<p>)+", variable(2)},
        };

        const std::vector<tuple_type> expected{
            {{0, 1}, {1, 10}, {2, 11}},
            {{0, 1}, {1, 10}, {2, 12}},
            {{0, 2}, {1, 20}, {2, 21}},
        };

        // 1. Direct table_join_algorithm
        cgd::crpq::table_join_algorithm<index_type, iterator_type> direct_algo(source, index, {{"<p>", 1}, {"<q>", 2}});
        result_sink direct_results;
        REQUIRE(direct_algo.join(direct_results) == cgd::query::completion::complete);
        REQUIRE(normalize(std::move(direct_results.tuples)) == expected);

        // 2. Main algorithm with strategy = execution_strategy::table_join
        algorithm_type unified_algo(source, index, {{"<p>", 1}, {"<q>", 2}}, cgd::crpq::execution_strategy::table_join);
        result_sink unified_results;
        REQUIRE(unified_algo.join(unified_results) == cgd::query::completion::complete);
        REQUIRE(normalize(std::move(unified_results.tuples)) == expected);

        // 3. Limited results
        result_sink limited_results;
        REQUIRE(unified_algo.join(limited_results, 1) == cgd::query::completion::result_limit_reached);
        REQUIRE(limited_results.tuples.size() == 1);
    }

    SECTION("forward anchored path") {
        cgd::crpq::query source{
            triple(variable(0), 2, variable(1)),
            cgd::crpq::path_pattern{constant(10), "(<p>)+", variable(2)},
        };

        const std::vector<tuple_type> expected{
            {{0, 1}, {1, 10}, {2, 11}},
            {{0, 1}, {1, 10}, {2, 12}},
            {{0, 2}, {1, 20}, {2, 11}},
            {{0, 2}, {1, 20}, {2, 12}},
            {{0, 3}, {1, 30}, {2, 11}},
            {{0, 3}, {1, 30}, {2, 12}},
        };

        algorithm_type algo(source, index, {{"<p>", 1}, {"<q>", 2}}, cgd::crpq::execution_strategy::table_join);
        result_sink results;
        algo.join(results);
        REQUIRE(normalize(std::move(results.tuples)) == expected);
    }

    SECTION("ground path filter") {
        cgd::crpq::query reachable_source{
            triple(variable(0), 2, variable(1)),
            cgd::crpq::path_pattern{constant(10), "(<p>)+", constant(12)},
        };
        algorithm_type reach_algo(reachable_source, index, {{"<p>", 1}, {"<q>", 2}}, cgd::crpq::execution_strategy::table_join);
        result_sink reach_res;
        reach_algo.join(reach_res);
        REQUIRE(reach_res.tuples.size() == 3);

        cgd::crpq::query unreachable_source{
            triple(variable(0), 2, variable(1)),
            cgd::crpq::path_pattern{constant(10), "(<p>)+", constant(99)},
        };
        algorithm_type unreach_algo(unreachable_source, index, {{"<p>", 1}, {"<q>", 2}}, cgd::crpq::execution_strategy::table_join);
        result_sink unreach_res;
        unreach_algo.join(unreach_res);
        REQUIRE(unreach_res.tuples.empty());
    }

    SECTION("deadline propagation during table construction and join") {
        cgd::crpq::query source{
            triple(variable(0), 2, variable(1)),
            cgd::crpq::path_pattern{variable(1), "(<p>)+", variable(2)},
        };

        // 1. Direct table_join_algorithm with expired deadline
        cgd::crpq::table_join_algorithm<index_type, iterator_type> direct_algo(source, index, {{"<p>", 1}, {"<q>", 2}});
        cgd::query::execution_options options;
        options.deadline = cgd::query::execution_options::clock_type::now();
        result_sink direct_results;
        REQUIRE(direct_algo.join(direct_results, options) == cgd::query::completion::timed_out);
        REQUIRE(direct_results.tuples.empty());

        // 2. Main algorithm with strategy = execution_strategy::table_join and expired deadline
        algorithm_type unified_algo(source, index, {{"<p>", 1}, {"<q>", 2}}, cgd::crpq::execution_strategy::table_join);
        result_sink unified_results;
        REQUIRE(unified_algo.join(unified_results, options) == cgd::query::completion::timed_out);
        REQUIRE(unified_results.tuples.empty());
    }

    SECTION("anchored backward path with large node IDs joined with triples (Query 106 pattern)") {
        std::vector<cgd::rdf::triple> large_data = {
            {{1000, 1, 35409}},
            {{1000, 2, 2000}},
            {{2000, 2, 28319}},
            {{3000, 2, 28319}},
        };
        index_type large_index(large_data);

        cgd::crpq::query q106_source{
            triple(variable(0), 1, constant(35409)),
            triple(variable(0), 2, variable(1)),
            cgd::crpq::path_pattern{variable(1), "(<p>)*", constant(28319)},
        };

        algorithm_type algo(q106_source, large_index, {{"<p>", 2}}, cgd::crpq::execution_strategy::table_join);
        result_sink res;
        REQUIRE(algo.join(res) == cgd::query::completion::complete);
        REQUIRE(res.tuples.size() == 1);
        const std::vector<tuple_type> expected{
            {{0, 1000}, {1, 2000}},
        };
        REQUIRE(normalize(std::move(res.tuples)) == expected);
    }

    SECTION("sparse binary table with large node IDs joined with triples") {
        std::vector<cgd::rdf::triple> large_data = {
            {{100000, 1, 200000}},
            {{200000, 2, 300000}},
            {{300000, 2, 400000}},
            {{100000, 1, 500000}},
            {{500000, 2, 600000}},
        };
        index_type large_index(large_data);

        cgd::crpq::query sparse_source{
            triple(variable(0), 1, variable(1)),
            cgd::crpq::path_pattern{variable(1), "(<p>)+", variable(2)},
        };

        algorithm_type algo(sparse_source, large_index, {{"<p>", 2}}, cgd::crpq::execution_strategy::table_join);
        result_sink res;
        REQUIRE(algo.join(res) == cgd::query::completion::complete);
        REQUIRE(res.tuples.size() == 3);
        const std::vector<tuple_type> expected{
            {{0, 100000}, {1, 200000}, {2, 300000}},
            {{0, 100000}, {1, 200000}, {2, 400000}},
            {{0, 100000}, {1, 500000}, {2, 600000}},
        };
        REQUIRE(normalize(std::move(res.tuples)) == expected);
    }
}

TEST_CASE("CRPQ post-verification variant agrees with streaming evaluation", "[crpq][post_verify]") {
    auto data = graph();
    index_type index(data);

    SECTION("joined path atom") {
        cgd::crpq::query source{
            triple(variable(0), 2, variable(1)),
            cgd::crpq::path_pattern{variable(1), "(<p>)+", variable(2)},
        };

        const std::vector<tuple_type> expected{
            {{0, 1}, {1, 10}, {2, 11}},
            {{0, 1}, {1, 10}, {2, 12}},
            {{0, 2}, {1, 20}, {2, 21}},
        };

        // 1. Direct post_verify_algorithm
        cgd::crpq::post_verify_algorithm<index_type, iterator_type> direct_algo(source, index, {{"<p>", 1}, {"<q>", 2}});
        result_sink direct_results;
        REQUIRE(direct_algo.join(direct_results) == cgd::query::completion::complete);
        REQUIRE(normalize(std::move(direct_results.tuples)) == expected);

        // 2. Main algorithm with strategy = execution_strategy::post_verify
        algorithm_type unified_algo(source, index, {{"<p>", 1}, {"<q>", 2}}, cgd::crpq::execution_strategy::post_verify);
        result_sink unified_results;
        REQUIRE(unified_algo.join(unified_results) == cgd::query::completion::complete);
        REQUIRE(normalize(std::move(unified_results.tuples)) == expected);

        // 3. Limited results
        result_sink limited_results;
        REQUIRE(unified_algo.join(limited_results, 1) == cgd::query::completion::result_limit_reached);
        REQUIRE(limited_results.tuples.size() == 1);
    }

    SECTION("pure filter path with bidirectional reachability") {
        cgd::crpq::query source{
            triple(variable(0), 2, variable(1)),
            triple(variable(1), 1, variable(2)),
            cgd::crpq::path_pattern{variable(1), "(<p>)+", variable(2)},
        };

        algorithm_type bidi_algo(source, index, {{"<p>", 1}, {"<q>", 2}}, cgd::crpq::execution_strategy::post_verify,
                                 cgd::rpq::evaluation::nodewise, cgd::rpq::reachability_mode::bidirectional);
        result_sink bidi_results;
        bidi_algo.join(bidi_results);

        const std::vector<tuple_type> expected{
            {{0, 1}, {1, 10}, {2, 11}},
            {{0, 2}, {1, 20}, {2, 21}},
        };
        REQUIRE(normalize(std::move(bidi_results.tuples)) == expected);
    }

    SECTION("path-only query without triples") {
        cgd::crpq::query source{
            cgd::crpq::path_pattern{variable(0), "(<p>)+", variable(1)},
        };

        algorithm_type streaming_algo(source, index, {{"<p>", 1}, {"<q>", 2}}, cgd::crpq::execution_strategy::streaming);
        algorithm_type post_algo(source, index, {{"<p>", 1}, {"<q>", 2}}, cgd::crpq::execution_strategy::post_verify);

        result_sink streaming_res;
        result_sink post_res;
        streaming_algo.join(streaming_res);
        post_algo.join(post_res);

        REQUIRE(!streaming_res.tuples.empty());
        REQUIRE(normalize(std::move(post_res.tuples)) == normalize(std::move(streaming_res.tuples)));
    }

    SECTION("ground path filter") {
        cgd::crpq::query unreachable_source{
            triple(variable(0), 2, variable(1)),
            cgd::crpq::path_pattern{constant(10), "(<p>)+", constant(99)},
        };
        algorithm_type unreach_algo(unreachable_source, index, {{"<p>", 1}, {"<q>", 2}}, cgd::crpq::execution_strategy::post_verify);
        result_sink unreach_res;
        unreach_algo.join(unreach_res);
        REQUIRE(unreach_res.tuples.empty());
    }

    SECTION("grouped duplicate endpoints batch evaluation") {
        std::vector<cgd::rdf::triple> dup_data{
            {{1, 2, 10}}, {{2, 2, 10}}, {{3, 2, 10}},
            {{10, 1, 11}}, {{11, 1, 12}},
        };
        index_type dup_index(dup_data);
        cgd::crpq::query source{
            triple(variable(0), 2, variable(1)),
            cgd::crpq::path_pattern{variable(1), "(<p>)+", variable(2)},
        };

        algorithm_type streaming_algo(source, dup_index, {{"<p>", 1}, {"<q>", 2}}, cgd::crpq::execution_strategy::streaming);
        algorithm_type table_algo(source, dup_index, {{"<p>", 1}, {"<q>", 2}}, cgd::crpq::execution_strategy::table_join);
        algorithm_type post_algo(source, dup_index, {{"<p>", 1}, {"<q>", 2}}, cgd::crpq::execution_strategy::post_verify);

        result_sink s_res, t_res, p_res;
        streaming_algo.join(s_res);
        table_algo.join(t_res);
        post_algo.join(p_res);

        REQUIRE(p_res.tuples.size() == 6);
        REQUIRE(normalize(p_res.tuples) == normalize(s_res.tuples));
        REQUIRE(normalize(p_res.tuples) == normalize(t_res.tuples));
    }

    SECTION("backward generator path") {
        cgd::crpq::query source{
            triple(variable(0), 1, variable(2)), // binds ?0 and ?2
            cgd::crpq::path_pattern{variable(1), "(<p>)+", variable(2)}, // ?1 is free, ?2 is bound
        };

        algorithm_type streaming_algo(source, index, {{"<p>", 1}, {"<q>", 2}}, cgd::crpq::execution_strategy::streaming);
        algorithm_type table_algo(source, index, {{"<p>", 1}, {"<q>", 2}}, cgd::crpq::execution_strategy::table_join);
        algorithm_type post_algo(source, index, {{"<p>", 1}, {"<q>", 2}}, cgd::crpq::execution_strategy::post_verify);

        result_sink s_res, t_res, p_res;
        streaming_algo.join(s_res);
        table_algo.join(t_res);
        post_algo.join(p_res);

        REQUIRE(!p_res.tuples.empty());
        REQUIRE(normalize(p_res.tuples) == normalize(s_res.tuples));
        REQUIRE(normalize(p_res.tuples) == normalize(t_res.tuples));
    }

    SECTION("multiple RPQ paths") {
        cgd::crpq::query source{
            triple(variable(0), 2, variable(1)),
            cgd::crpq::path_pattern{variable(1), "(<p>)+", variable(2)},
            cgd::crpq::path_pattern{variable(2), "(<p>)+", variable(3)},
        };

        algorithm_type streaming_algo(source, index, {{"<p>", 1}, {"<q>", 2}}, cgd::crpq::execution_strategy::streaming);
        algorithm_type table_algo(source, index, {{"<p>", 1}, {"<q>", 2}}, cgd::crpq::execution_strategy::table_join);
        algorithm_type post_algo(source, index, {{"<p>", 1}, {"<q>", 2}}, cgd::crpq::execution_strategy::post_verify);

        result_sink s_res, t_res, p_res;
        streaming_algo.join(s_res);
        table_algo.join(t_res);
        post_algo.join(p_res);

        REQUIRE(!p_res.tuples.empty());
        REQUIRE(normalize(p_res.tuples) == normalize(s_res.tuples));
        REQUIRE(normalize(p_res.tuples) == normalize(t_res.tuples));
    }

    SECTION("direction-adaptive filter path (fewer objects than subjects)") {
        std::vector<cgd::rdf::triple> many_s_data{
            {{1, 2, 11}}, {{2, 2, 11}}, {{3, 2, 11}},
            {{1, 1, 10}}, {{10, 1, 11}},
        };
        index_type many_s_index(many_s_data);
        cgd::crpq::query source{
            triple(variable(0), 2, variable(1)),
            cgd::crpq::path_pattern{variable(0), "(<p>)+", variable(1)},
        };

        algorithm_type streaming_algo(source, many_s_index, {{"<p>", 1}, {"<q>", 2}}, cgd::crpq::execution_strategy::streaming);
        algorithm_type table_algo(source, many_s_index, {{"<p>", 1}, {"<q>", 2}}, cgd::crpq::execution_strategy::table_join);
        algorithm_type post_algo(source, many_s_index, {{"<p>", 1}, {"<q>", 2}}, cgd::crpq::execution_strategy::post_verify);
        algorithm_type bidi_algo(source, many_s_index, {{"<p>", 1}, {"<q>", 2}}, cgd::crpq::execution_strategy::post_verify,
                                 cgd::rpq::evaluation::nodewise, cgd::rpq::reachability_mode::bidirectional);

        result_sink s_res, t_res, p_res, b_res;
        streaming_algo.join(s_res);
        table_algo.join(t_res);
        post_algo.join(p_res);
        bidi_algo.join(b_res);

        REQUIRE(p_res.tuples.size() == 1);
        REQUIRE(normalize(p_res.tuples) == normalize(s_res.tuples));
        REQUIRE(normalize(p_res.tuples) == normalize(t_res.tuples));
        REQUIRE(normalize(p_res.tuples) == normalize(b_res.tuples));
    }

    SECTION("disconnected unanchored path with result limit (Query 147 shape)") {
        cgd::crpq::query source{
            triple(variable(0), 2, variable(1)),
            cgd::crpq::path_pattern{variable(2), "(<p>)+", variable(3)},
        };

        algorithm_type post_algo(source, index, {{"<p>", 1}, {"<q>", 2}}, cgd::crpq::execution_strategy::post_verify);
        result_sink limited_results;
        const auto status = post_algo.join(limited_results, 2);
        REQUIRE(status == cgd::query::completion::result_limit_reached);
        REQUIRE(limited_results.tuples.size() == 2);
    }
}

TEST_CASE("CRPQ differential equivalence across streaming, table join, and post-verify strategies", "[crpq][differential]") {
    auto data = graph();
    index_type index(data);

    // Multi-atom query
    cgd::crpq::query source{
        triple(variable(0), 2, variable(1)),
        cgd::crpq::path_pattern{variable(1), "(<p>)+", variable(2)},
    };

    algorithm_type streaming_algo(source, index, {{"<p>", 1}, {"<q>", 2}}, cgd::crpq::execution_strategy::streaming);
    algorithm_type table_algo(source, index, {{"<p>", 1}, {"<q>", 2}}, cgd::crpq::execution_strategy::table_join);
    algorithm_type post_algo(source, index, {{"<p>", 1}, {"<q>", 2}}, cgd::crpq::execution_strategy::post_verify);

    result_sink res_streaming;
    result_sink res_table;
    result_sink res_post;

    streaming_algo.join(res_streaming);
    table_algo.join(res_table);
    post_algo.join(res_post);

    REQUIRE(res_streaming.tuples.size() == 3);
    REQUIRE(normalize(res_streaming.tuples) == normalize(res_table.tuples));
    REQUIRE(normalize(res_streaming.tuples) == normalize(res_post.tuples));

    SECTION("equivalence with Ring indexes") {
        using ring_index_t = cgd::ring::index<>;
        using ring_iter_t = cgd::ring::iterator<ring_index_t, uint8_t, uint64_t>;
        using ring_algo_t = cgd::crpq::algorithm<ring_index_t, ring_iter_t>;

        ring_index_t ring_index(data);

        ring_algo_t ring_streaming(source, ring_index, {{"<p>", 1}, {"<q>", 2}}, cgd::crpq::execution_strategy::streaming);
        ring_algo_t ring_table(source, ring_index, {{"<p>", 1}, {"<q>", 2}}, cgd::crpq::execution_strategy::table_join);
        ring_algo_t ring_post(source, ring_index, {{"<p>", 1}, {"<q>", 2}}, cgd::crpq::execution_strategy::post_verify);

        class ring_sink {
          public:
            std::vector<ring_algo_t::tuple_type> tuples;
            void add(const ring_algo_t::tuple_type& tuple) { tuples.push_back(tuple); }
            std::size_t size() const { return tuples.size(); }
        };

        ring_sink r_streaming, r_table, r_post;
        ring_streaming.join(r_streaming);
        ring_table.join(r_table);
        ring_post.join(r_post);

        REQUIRE(r_streaming.tuples.size() == 3);
        REQUIRE(normalize(r_streaming.tuples) == normalize(r_table.tuples));
        REQUIRE(normalize(r_streaming.tuples) == normalize(r_post.tuples));
    }
}

TEST_CASE("CRPQ iring algorithm evaluates mixed queries and agrees with standard CRPQ", "[crpq][iring]") {
    auto data = graph();
    cgd::crpq::query source{
        triple(variable(0), 2, variable(1)),
        cgd::crpq::path_pattern{variable(1), "(<p>)+", variable(2)},
    };
    const std::vector<tuple_type> expected{
        {{0, 1}, {1, 10}, {2, 11}},
        {{0, 1}, {1, 10}, {2, 12}},
        {{0, 2}, {1, 20}, {2, 21}},
    };

    SECTION("binary ring") {
        using ring_index_t = cgd::ring::index<>;
        using ring_iter_t = cgd::ring::iterator<ring_index_t, uint8_t, uint64_t>;
        using iring_algo_t = cgd::crpq::iring_algorithm<ring_index_t, ring_iter_t>;

        ring_index_t index(data);
        iring_algo_t algo(source, index, {{"<p>", 1}, {"<q>", 2}});
        result_sink results;
        REQUIRE(algo.join(results) == cgd::query::completion::complete);
        REQUIRE(normalize(std::move(results.tuples)) == expected);
    }

    SECTION("byte ring (b-ring)") {
        using bring_index_t = cgd::ring::byte_index;
        using bring_iter_t = cgd::ring::iterator<bring_index_t, uint8_t, uint64_t>;
        using iring_algo_t = cgd::crpq::iring_algorithm<bring_index_t, bring_iter_t>;

        bring_index_t index(data);
        iring_algo_t algo(source, index, {{"<p>", 1}, {"<q>", 2}});
        result_sink results;
        REQUIRE(algo.join(results) == cgd::query::completion::complete);
        REQUIRE(normalize(std::move(results.tuples)) == expected);
    }

    SECTION("compressed byte ring (cb-ring)") {
        using cbring_index_t = cgd::ring::compressed_byte_index;
        using cbring_iter_t = cgd::ring::iterator<cbring_index_t, uint8_t, uint64_t>;
        using iring_algo_t = cgd::crpq::iring_algorithm<cbring_index_t, cbring_iter_t>;

        cbring_index_t index(data);
        iring_algo_t algo(source, index, {{"<p>", 1}, {"<q>", 2}});
        result_sink results;
        REQUIRE(algo.join(results) == cgd::query::completion::complete);
        REQUIRE(normalize(std::move(results.tuples)) == expected);
    }

    SECTION("unidirectional ring (u-ring)") {
        using uring_index_t = cgd::ring::unidirectional_index<>;
        using uring_iter_t = cgd::ring::unidirectional_iterator<uring_index_t, uint8_t, uint64_t>;
        using iring_algo_t = cgd::crpq::iring_algorithm<uring_index_t, uring_iter_t>;

        uring_index_t index(data);
        iring_algo_t algo(source, index, {{"<p>", 1}, {"<q>", 2}});
        result_sink results;
        REQUIRE(algo.join(results) == cgd::query::completion::complete);
        REQUIRE(normalize(std::move(results.tuples)) == expected);
    }

    SECTION("byte unidirectional ring (b-uring)") {
        using buring_index_t = cgd::ring::byte_unidirectional_index;
        using buring_iter_t = cgd::ring::unidirectional_iterator<buring_index_t, uint8_t, uint64_t>;
        using iring_algo_t = cgd::crpq::iring_algorithm<buring_index_t, buring_iter_t>;

        buring_index_t index(data);
        iring_algo_t algo(source, index, {{"<p>", 1}, {"<q>", 2}});
        result_sink results;
        REQUIRE(algo.join(results) == cgd::query::completion::complete);
        REQUIRE(normalize(std::move(results.tuples)) == expected);
    }

    SECTION("compressed byte unidirectional ring (cb-uring)") {
        using cburing_index_t = cgd::ring::compressed_byte_unidirectional_index;
        using cburing_iter_t = cgd::ring::unidirectional_iterator<cburing_index_t, uint8_t, uint64_t>;
        using iring_algo_t = cgd::crpq::iring_algorithm<cburing_index_t, cburing_iter_t>;

        cburing_index_t index(data);
        iring_algo_t algo(source, index, {{"<p>", 1}, {"<q>", 2}});
        result_sink results;
        REQUIRE(algo.join(results) == cgd::query::completion::complete);
        REQUIRE(normalize(std::move(results.tuples)) == expected);
    }
}

TEST_CASE("CRPQ iring VEO prioritizes disjoint triple intersections", "[crpq][iring][veo]") {
    std::vector<cgd::rdf::triple> skewed_data{
        {{1, 2, 10}}, {{2, 2, 20}},
        {{100, 3, 1000}}, {{200, 3, 2000}},
        {{10, 1, 11}}, {{11, 1, 12}},
    };

    using ring_index_t = cgd::ring::index<>;
    using ring_iter_t = cgd::ring::iterator<ring_index_t, uint8_t, uint64_t>;
    using iring_algo_t = cgd::crpq::iring_algorithm<ring_index_t, ring_iter_t>;

    ring_index_t index(skewed_data);
    cgd::crpq::query source{
        triple(variable(0), 2, variable(1)),
        triple(variable(1), 3, variable(2)),
        cgd::crpq::path_pattern{variable(2), "(<p>)+", variable(3)},
    };

    iring_algo_t algo(source, index, {{"<p>", 1}});
    result_sink results;
    REQUIRE(algo.join(results) == cgd::query::completion::complete);
    REQUIRE(results.tuples.empty());
}

TEST_CASE("CRPQ adaptive iring algorithm evaluates mixed queries and agrees with standard CRPQ", "[crpq][iring][adaptive]") {
    std::vector<cgd::rdf::triple> data{
        {{1, 1, 2}},
        {{2, 1, 3}},
        {{3, 2, 4}},
        {{1, 2, 4}},
        {{4, 1, 5}},
    };

    cgd::crpq::query source{
        triple(variable(0), 1, variable(1)),
        cgd::crpq::path_pattern{variable(1), "(<q>)+", variable(2)},
    };

    using ring_index_t = cgd::ring::index<>;
    using ring_iter_t = cgd::ring::iterator<ring_index_t, uint8_t, uint64_t>;
    using adaptive_algo_t = cgd::crpq::algorithm<ring_index_t, ring_iter_t>;
    using iring_adaptive_algo_t = cgd::crpq::iring_adaptive_algorithm<ring_index_t, ring_iter_t>;

    ring_index_t index(data);
    adaptive_algo_t ref_algo(source, index, {{"<p>", 1}, {"<q>", 2}});
    iring_adaptive_algo_t test_algo(source, index, {{"<p>", 1}, {"<q>", 2}});

    result_sink ref_results;
    result_sink test_results;
    REQUIRE(ref_algo.join(ref_results) == cgd::query::completion::complete);
    REQUIRE(test_algo.join(test_results) == cgd::query::completion::complete);

    auto expected = normalize(std::move(ref_results.tuples));
    auto actual = normalize(std::move(test_results.tuples));
    REQUIRE(actual == expected);
    REQUIRE_FALSE(actual.empty());

    SECTION("byte ring (b-ring) with adaptive iring") {
        using bring_index_t = cgd::ring::byte_index;
        using bring_iter_t = cgd::ring::iterator<bring_index_t, uint8_t, uint64_t>;
        using bring_iring_adaptive_t = cgd::crpq::iring_adaptive_algorithm<bring_index_t, bring_iter_t>;

        bring_index_t bring_idx(data);
        bring_iring_adaptive_t bring_algo(source, bring_idx, {{"<p>", 1}, {"<q>", 2}});
        result_sink bring_results;
        REQUIRE(bring_algo.join(bring_results) == cgd::query::completion::complete);
        REQUIRE(normalize(std::move(bring_results.tuples)) == expected);
    }

    SECTION("compressed byte ring (cb-ring) with adaptive iring") {
        using cbring_index_t = cgd::ring::compressed_byte_index;
        using cbring_iter_t = cgd::ring::iterator<cbring_index_t, uint8_t, uint64_t>;
        using cbring_iring_adaptive_t = cgd::crpq::iring_adaptive_algorithm<cbring_index_t, cbring_iter_t>;

        cbring_index_t cbring_idx(data);
        cbring_iring_adaptive_t cbring_algo(source, cbring_idx, {{"<p>", 1}, {"<q>", 2}});
        result_sink cbring_results;
        REQUIRE(cbring_algo.join(cbring_results) == cgd::query::completion::complete);
        REQUIRE(normalize(std::move(cbring_results.tuples)) == expected);
    }

    SECTION("byte unidirectional ring (b-uring) with adaptive iring") {
        using buring_index_t = cgd::ring::byte_unidirectional_index;
        using buring_iter_t = cgd::ring::unidirectional_iterator<buring_index_t, uint8_t, uint64_t>;
        using buring_iring_adaptive_t = cgd::crpq::iring_adaptive_algorithm<buring_index_t, buring_iter_t>;

        buring_index_t buring_idx(data);
        buring_iring_adaptive_t buring_algo(source, buring_idx, {{"<p>", 1}, {"<q>", 2}});
        result_sink buring_results;
        REQUIRE(buring_algo.join(buring_results) == cgd::query::completion::complete);
        REQUIRE(normalize(std::move(buring_results.tuples)) == expected);
    }

    SECTION("compressed byte unidirectional ring (cb-uring) with adaptive iring") {
        using cburing_index_t = cgd::ring::compressed_byte_unidirectional_index;
        using cburing_iter_t = cgd::ring::unidirectional_iterator<cburing_index_t, uint8_t, uint64_t>;
        using cburing_iring_adaptive_t = cgd::crpq::iring_adaptive_algorithm<cburing_index_t, cburing_iter_t>;

        cburing_index_t cburing_idx(data);
        cburing_iring_adaptive_t cburing_algo(source, cburing_idx, {{"<p>", 1}, {"<q>", 2}});
        result_sink cburing_results;
        REQUIRE(cburing_algo.join(cburing_results) == cgd::query::completion::complete);
        REQUIRE(normalize(std::move(cburing_results.tuples)) == expected);
    }
}

TEST_CASE("path_cursor filters anchor degree by boundary predicates for 2-variable RPQs", "[crpq][veo]") {
    // Anchor node 100 has 50 incoming <p1> edges and 2 incoming <p2> edges,
    // plus 20 outgoing <p1> edges and 1 outgoing <p2> edge.
    std::vector<cgd::rdf::triple> data;
    for (uint32_t i = 1; i <= 50; ++i) {
        data.push_back({1000 + i, 1, 100}); // <p1> incoming to 100
    }
    data.push_back({2001, 2, 100}); // <p2> incoming to 100
    data.push_back({2002, 2, 100}); // <p2> incoming to 100

    for (uint32_t i = 1; i <= 20; ++i) {
        data.push_back({100, 1, 3000 + i}); // <p1> outgoing from 100
    }
    data.push_back({100, 2, 4001}); // <p2> outgoing from 100

    index_type index(data);
    const std::unordered_map<std::string, uint64_t> preds{{"<p1>", 1}, {"<p2>", 2}};

    SECTION("2-variable plus path uses boundary-predicate-filtered degree") {
        cgd::crpq::query q{cgd::crpq::path_pattern{variable(0), "(<p2>)+", variable(1)}};
        cgd::crpq::compiled_query compiled(q, preds);
        REQUIRE(compiled.patterns().size() == 1);

        cgd::crpq::detail::path_cursor<index_type, iterator_type> cursor(
            std::move(std::get<cgd::crpq::compiled_path_pattern>(compiled.patterns()[0])), index);

        // Bind object ?v1 = 100 -> subject ?v0 weight should reflect <p2> incoming degree (2), not 52.
        cursor.down(1, 100);
        REQUIRE(cursor.weight(0) == 2);
        cursor.up(1);

        // Bind subject ?v0 = 100 -> object ?v1 weight should reflect <p2> outgoing degree (1), not 21.
        cursor.down(0, 100);
        REQUIRE(cursor.weight(1) == 1);
        cursor.up(0);
    }

    SECTION("2-variable star path adds 1 for empty path acceptance") {
        cgd::crpq::query q{cgd::crpq::path_pattern{variable(0), "(<p2>)*", variable(1)}};
        cgd::crpq::compiled_query compiled(q, preds);
        REQUIRE(compiled.patterns().size() == 1);

        cgd::crpq::detail::path_cursor<index_type, iterator_type> cursor(
            std::move(std::get<cgd::crpq::compiled_path_pattern>(compiled.patterns()[0])), index);

        cursor.down(1, 100);
        REQUIRE(cursor.weight(0) == 3); // 2 + 1
        cursor.up(1);
    }

    SECTION("1-variable RPQ with constant subject also uses boundary-predicate-filtered degree") {
        cgd::crpq::query q{cgd::crpq::path_pattern{cgd::ltj::term_pattern{100, false}, "(<p2>)+", variable(0)}};
        cgd::crpq::compiled_query compiled(q, preds);
        REQUIRE(compiled.patterns().size() == 1);

        cgd::crpq::detail::path_cursor<index_type, iterator_type> cursor(
            std::move(std::get<cgd::crpq::compiled_path_pattern>(compiled.patterns()[0])), index);

        // <p2> outgoing degree of 100 (1), not the raw outgoing degree (21).
        REQUIRE(cursor.weight(0) == 1);
        REQUIRE(cursor.producer_cost(0) == 1);
    }

    SECTION("1-variable RPQ with constant object also uses boundary-predicate-filtered degree") {
        cgd::crpq::query q{cgd::crpq::path_pattern{variable(0), "(<p2>)+", cgd::ltj::term_pattern{100, false}}};
        cgd::crpq::compiled_query compiled(q, preds);
        REQUIRE(compiled.patterns().size() == 1);

        cgd::crpq::detail::path_cursor<index_type, iterator_type> cursor(
            std::move(std::get<cgd::crpq::compiled_path_pattern>(compiled.patterns()[0])), index);

        // <p2> incoming degree of 100 (2), not the raw incoming degree.
        REQUIRE(cursor.weight(0) == 2);
    }
}

TEST_CASE("path_cursor probes directly on bidirectional_session with uniform per-anchor budget",
          "[crpq][veo][bidirectional]") {
    using index_type = cgd::ring::index<>;
    using iterator_type = cgd::ring::iterator<index_type, uint8_t, uint64_t>;
    using cursor_type = cgd::crpq::detail::path_cursor<index_type, iterator_type>;

    // Chain of length 100 on <p2> (completes within kProbeBudget = 1024)
    // and chain of length 1100 starting at 10000 (exceeds kProbeBudget = 1024).
    std::vector<cgd::rdf::triple> data;
    for (uint64_t i = 1; i <= 100; ++i) {
        data.push_back({i, 2, i + 1});
    }
    for (uint64_t i = 10000; i < 11100; ++i) {
        data.push_back({i, 2, i + 1});
    }
    index_type index(data);
    const std::unordered_map<std::string, uint64_t> preds{{"<p2>", 2}};

    SECTION("2-variable RPQ exceeding probe budget returns observed lower bound and supports() stays exact") {
        cgd::crpq::query q{cgd::crpq::path_pattern{variable(0), "(<p2>)+", variable(1)}};
        cgd::crpq::compiled_query compiled(q, preds);
        cursor_type cursor(
            std::move(std::get<cgd::crpq::compiled_path_pattern>(compiled.patterns()[0])),
            index, cgd::rpq::evaluation::nodewise, cgd::rpq::reachability_mode::bidirectional);

        cursor.down(0, 10000);
        const auto w = cursor.weight(1);
        REQUIRE(w >= cursor_type::kProbeBudget);
        REQUIRE(cursor.producer_cost(1) == w);

        cgd::query::execution_context ctx;
        REQUIRE(cursor.supports(1, 10010, ctx));
        REQUIRE(cursor.supports(1, 11099, ctx));
        REQUIRE_FALSE(cursor.supports(1, 10000, ctx));
        cursor.up(0);
    }

    SECTION("1-variable RPQ within probe budget completes with exact cardinality") {
        cgd::crpq::query q{cgd::crpq::path_pattern{cgd::ltj::term_pattern{1, false}, "(<p2>)+", variable(0)}};
        cgd::crpq::compiled_query compiled(q, preds);
        cursor_type cursor(
            std::move(std::get<cgd::crpq::compiled_path_pattern>(compiled.patterns()[0])),
            index, cgd::rpq::evaluation::nodewise, cgd::rpq::reachability_mode::bidirectional);

        const auto w = cursor.weight(0);
        REQUIRE(w == 100);

        cgd::query::execution_context ctx;
        REQUIRE(cursor.supports(0, 101, ctx));
        REQUIRE_FALSE(cursor.supports(0, 1, ctx));
    }
}

TEST_CASE("Mixed QID-143-like CRPQ produces consistent results across VEOs and indexes", "[crpq][veo]") {
    // ?x1 <p1> ?x2 . ?x1 <p1> ?x3 . ?x3 (<p2>)+ ?x2
    std::vector<cgd::rdf::triple> data{
        {1, 1, 10}, {1, 1, 20}, {20, 2, 10},
        {2, 1, 11}, {2, 1, 21}, {21, 2, 22}, {22, 2, 11},
        {3, 1, 12}, {3, 1, 23}, // no <p2> path from 23 to 12
    };
    // Add extra <p1> noise around node 10
    for (uint32_t i = 0; i < 20; ++i) {
        data.push_back({100 + i, 1, 10});
    }

    cgd::crpq::query q{
        triple(variable(0), 1, variable(1)),
        triple(variable(0), 1, variable(2)),
        cgd::crpq::path_pattern{variable(2), "(<p2>)+", variable(1)},
    };
    const std::unordered_map<std::string, uint64_t> preds{{"<p1>", 1}, {"<p2>", 2}};

    index_type cltj_idx(data);
    cgd::crpq::algorithm<index_type, iterator_type> cltj_adaptive(q, cltj_idx, preds);
    cgd::crpq::iring_algorithm<index_type, iterator_type> cltj_global(q, cltj_idx, preds);

    result_sink adaptive_res;
    result_sink global_res;
    REQUIRE(cltj_adaptive.join(adaptive_res) == cgd::query::completion::complete);
    REQUIRE(cltj_global.join(global_res) == cgd::query::completion::complete);

    const auto expected = normalize(std::move(global_res.tuples));
    REQUIRE(expected.size() == 2);
    REQUIRE(normalize(std::move(adaptive_res.tuples)) == expected);

    SECTION("b-ring adaptive and iring-adaptive match") {
        using bring_index_t = cgd::ring::byte_index;
        using bring_iter_t = cgd::ring::iterator<bring_index_t, uint8_t, uint64_t>;
        bring_index_t bring_idx(data);

        cgd::crpq::algorithm<bring_index_t, bring_iter_t> a1(q, bring_idx, preds);
        cgd::crpq::iring_adaptive_algorithm<bring_index_t, bring_iter_t> a2(q, bring_idx, preds);
        result_sink r1, r2;
        REQUIRE(a1.join(r1) == cgd::query::completion::complete);
        REQUIRE(a2.join(r2) == cgd::query::completion::complete);
        REQUIRE(normalize(std::move(r1.tuples)) == expected);
        REQUIRE(normalize(std::move(r2.tuples)) == expected);
    }

    SECTION("cb-ring adaptive and iring-adaptive match") {
        using cbring_index_t = cgd::ring::compressed_byte_index;
        using cbring_iter_t = cgd::ring::iterator<cbring_index_t, uint8_t, uint64_t>;
        cbring_index_t cbring_idx(data);

        cgd::crpq::algorithm<cbring_index_t, cbring_iter_t> a1(q, cbring_idx, preds);
        cgd::crpq::iring_adaptive_algorithm<cbring_index_t, cbring_iter_t> a2(q, cbring_idx, preds);
        result_sink r1, r2;
        REQUIRE(a1.join(r1) == cgd::query::completion::complete);
        REQUIRE(a2.join(r2) == cgd::query::completion::complete);
        REQUIRE(normalize(std::move(r1.tuples)) == expected);
        REQUIRE(normalize(std::move(r2.tuples)) == expected);
    }

    SECTION("b-uring adaptive and iring-adaptive match") {
        using buring_index_t = cgd::ring::byte_unidirectional_index;
        using buring_iter_t = cgd::ring::unidirectional_iterator<buring_index_t, uint8_t, uint64_t>;
        buring_index_t buring_idx(data);

        cgd::crpq::algorithm<buring_index_t, buring_iter_t> a1(q, buring_idx, preds);
        cgd::crpq::iring_adaptive_algorithm<buring_index_t, buring_iter_t> a2(q, buring_idx, preds);
        result_sink r1, r2;
        REQUIRE(a1.join(r1) == cgd::query::completion::complete);
        REQUIRE(a2.join(r2) == cgd::query::completion::complete);
        REQUIRE(normalize(std::move(r1.tuples)) == expected);
        REQUIRE(normalize(std::move(r2.tuples)) == expected);
    }
}

TEST_CASE("path_cursor::producer_cost reflects completed session size on subsequent passes", "[crpq][veo]") {
    // 100 -p2-> 200 -p2-> 201 -p2-> 202 -p2-> 203 -p2-> 204 (5 reachable nodes from 100)
    // 300 has no outgoing <p2> edges (0 reachable nodes)
    std::vector<cgd::rdf::triple> data{
        {100, 2, 200}, {200, 2, 201}, {201, 2, 202}, {202, 2, 203}, {203, 2, 204},
        {300, 1, 301},
    };

    index_type index(data);
    const std::unordered_map<std::string, uint64_t> preds{{"<p1>", 1}, {"<p2>", 2}};
    cgd::crpq::query q{cgd::crpq::path_pattern{variable(0), "(<p2>)+", variable(1)}};
    cgd::crpq::compiled_query compiled(q, preds);
    cgd::crpq::detail::path_cursor<index_type, iterator_type> cursor(
        std::move(std::get<cgd::crpq::compiled_path_pattern>(compiled.patterns()[0])), index);

    cgd::query::execution_context ctx;

    SECTION("completed non-empty session reports exact discovered size") {
        cursor.down(0, 100);
        // Bounded BFS probe discovers all 5 reachable nodes immediately.
        REQUIRE(cursor.producer_cost(1) == 5);

        std::vector<uint64_t> vals;
        for (uint64_t v = cursor.next_candidate(1, true, 0, ctx); v != 0;
             v = cursor.next_candidate(1, false, v, ctx)) {
            vals.push_back(v);
        }
        REQUIRE(vals.size() == 5);
        REQUIRE(cursor.producer_cost(1) == 5);
        cursor.up(0);
    }

    SECTION("completed empty session reports zero cost") {
        cursor.down(0, 300);
        REQUIRE(cursor.next_candidate(1, true, 0, ctx) == 0);
        REQUIRE(cursor.producer_cost(1) == 0);
        cursor.up(0);
    }
}

TEST_CASE("adaptive::next prioritizes connected frontier over disconnected lower-weight variables", "[crpq][veo]") {
    // Query: 100 <p1> ?v0 . ?v0 <p1> ?v1 . ?v1 <p2> ?v2 . ?v2 <p3> ?v3 . ?v3 <p4> 999
    // Make ?v0 cheapest initially (2 triples), ?v3 cheaper (3 triples) than ?v1 (10 triples).
    std::vector<cgd::rdf::triple> data{
        {100, 1, 1}, {100, 1, 2},
        {1, 1, 10}, {10, 2, 20}, {20, 3, 30}, {30, 4, 999},
    };
    for (uint32_t i = 1; i <= 9; ++i) {
        data.push_back({2, 1, 1000 + i}); // ?v0=2 has 9 extra <p1> edges
        data.push_back({500 + i, 2, 600 + i}); // ?v1 <p2> ?v2 has 10 triples
        data.push_back({700 + i, 3, 800 + i}); // ?v2 <p3> ?v3 has 10 triples
    }
    for (uint32_t i = 1; i <= 2; ++i) {
        data.push_back({300 + i, 4, 999}); // ?v3 <p4> 999 has 3 triples
    }

    cgd::crpq::query q{
        triple(cgd::ltj::term_pattern{100, false}, 1, variable(0)),
        triple(variable(0), 1, variable(1)),
        triple(variable(1), 2, variable(2)),
        triple(variable(2), 3, variable(3)),
        triple(variable(3), 4, cgd::ltj::term_pattern{999, false}),
    };
    const std::unordered_map<std::string, uint64_t> preds{{"<p1>", 1}, {"<p2>", 2}, {"<p3>", 3}, {"<p4>", 4}};

    index_type index(data);
    cgd::crpq::compiled_query plan(q, preds);

    std::vector<cgd::crpq::detail::mixed_cursor<index_type, iterator_type>> cursors;
    cgd::crpq::veo::adaptive<index_type, iterator_type>::var_to_cursors_type var_to_cursors;
    for (std::size_t i = 0; i < plan.patterns().size(); ++i) {
        const auto& tp = std::get<cgd::ltj::triple_pattern>(plan.patterns()[i]);
        cursors.emplace_back(tp, index);
        for (const auto& t : {tp.term_s, tp.term_p, tp.term_o}) {
            if (t.is_variable) {
                auto& vec = var_to_cursors[static_cast<uint8_t>(t.value)];
                if (std::find(vec.begin(), vec.end(), i) == vec.end()) {
                    vec.push_back(i);
                }
            }
        }
    }

    cgd::crpq::veo::adaptive<index_type, iterator_type> veo(&plan, &cursors, &var_to_cursors, &index);
    const auto first = veo.next();
    REQUIRE(first == 0); // ?v0 has weight 2
    veo.down();

    const auto second = veo.next();
    REQUIRE(second == 1); // ?v1 is connected to ?v0, beating disconnected ?v3 (weight 3)
    veo.done();
    veo.up();
    veo.done();

    cgd::crpq::algorithm<index_type, iterator_type> adaptive_algo(q, index, preds);
    cgd::crpq::iring_algorithm<index_type, iterator_type> global_algo(q, index, preds);
    result_sink r_adaptive, r_global;
    REQUIRE(adaptive_algo.join(r_adaptive) == cgd::query::completion::complete);
    REQUIRE(global_algo.join(r_global) == cgd::query::completion::complete);
    REQUIRE(r_adaptive.tuples.size() == 1);
    REQUIRE(normalize(std::move(r_adaptive.tuples)) == normalize(std::move(r_global.tuples)));
}

TEST_CASE("1-variable RPQ preserves session and producer_cost across unrelated down/up", "[crpq][veo]") {
    std::vector<cgd::rdf::triple> data{
        {100, 1, 200}, {200, 1, 201}, {201, 1, 202}, {202, 1, 203},
    };
    index_type index(data);
    const std::unordered_map<std::string, uint64_t> preds{{"<p1>", 1}};
    cgd::crpq::query q{cgd::crpq::path_pattern{constant(100), "(<p1>)+", variable(1)}};
    cgd::crpq::compiled_query compiled(q, preds);
    cgd::crpq::detail::path_cursor<index_type, iterator_type> cursor(
        std::move(std::get<cgd::crpq::compiled_path_pattern>(compiled.patterns()[0])), index);

    cgd::query::execution_context ctx;

    // Simulate outer variable 0 binding, expanding the 1-var RPQ, then backing out (up)
    cursor.down(0, 42);
    std::vector<uint64_t> vals;
    for (uint64_t v = cursor.next_candidate(1, true, 0, ctx); v != 0;
         v = cursor.next_candidate(1, false, v, ctx)) {
        vals.push_back(v);
    }
    REQUIRE(vals.size() == 4);
    REQUIRE(cursor.producer_cost(1) == 4);
    cursor.up(0);

    // Next outer binding: session must still be complete with cost/weight 4 and cached candidates
    cursor.down(0, 43);
    REQUIRE(cursor.weight(1) == 4);
    REQUIRE(cursor.producer_cost(1) == 4);
    REQUIRE(cursor.supports(1, 203, ctx));
    cursor.up(0);
}

TEST_CASE("CRPQ evaluates single-label self-loop path patterns (?x <p> ?x)", "[crpq][join][self-loop]") {
    std::vector<cgd::rdf::triple> data{
        {{1, 1, 1}},
        {{1, 1, 2}},
        {{2, 1, 3}},
        {{3, 1, 3}},
        {{1, 2, 10}},
        {{3, 2, 30}},
    };
    index_type index(data);

    cgd::crpq::query q{
        triple(variable(0), 2, variable(1)),
        cgd::crpq::path_pattern{variable(0), "<p>", variable(0)},
    };
    algorithm_type alg(q, index, {{"<p>", 1}});
    result_sink results;
    REQUIRE(alg.join(results) == cgd::query::completion::complete);

    const std::vector<tuple_type> expected{
        {{0, 1}, {1, 10}},
        {{0, 3}, {1, 30}},
    };
    REQUIRE(normalize(std::move(results.tuples)) == expected);

    SECTION("disconnected self-loop (?x <p> ?x) only emits actual self-loops") {
        cgd::crpq::query disconnected{
            triple(variable(0), 2, variable(1)),
            cgd::crpq::path_pattern{variable(2), "<p>", variable(2)},
        };
        algorithm_type disc_alg(disconnected, index, {{"<p>", 1}});
        result_sink disc_results;
        REQUIRE(disc_alg.join(disc_results) == cgd::query::completion::complete);

        const std::vector<tuple_type> disc_expected{
            {{0, 1}, {1, 10}, {2, 1}},
            {{0, 1}, {1, 10}, {2, 3}},
            {{0, 3}, {1, 30}, {2, 1}},
            {{0, 3}, {1, 30}, {2, 3}},
        };
        REQUIRE(normalize(std::move(disc_results.tuples)) == disc_expected);
    }
}

TEST_CASE("CRPQ handles absent single-label predicates (sentinel ID 0) on CLTJ and xCLTJ", "[crpq][join][absent]") {
    auto data = graph();
    cgd::cltj::index cltj_idx(data);
    cgd::cltj::metatrie_index xcltj_idx(data);

    cgd::crpq::query q{
        cgd::crpq::path_pattern{variable(0), "<present>", variable(1)},
        cgd::crpq::path_pattern{variable(0), "<absent>", variable(2)},
    };
    const cgd::rpq::automaton::predicate_map_type preds{{"<present>", 1}, {"<absent>", 0}};

    {
        using cltj_alg_t = cgd::crpq::algorithm<cgd::cltj::index, cgd::cltj::iterator<cgd::cltj::index, uint8_t, uint64_t>>;
        cltj_alg_t alg(q, cltj_idx, preds, cgd::crpq::execution_strategy::streaming,
                       cgd::rpq::evaluation::nodewise, cgd::rpq::reachability_mode::bidirectional);
        result_sink results;
        REQUIRE(alg.join(results) == cgd::query::completion::complete);
        REQUIRE(results.tuples.empty());
    }
    {
        using xcltj_alg_t = cgd::crpq::algorithm<
            cgd::cltj::metatrie_index,
            cgd::cltj::metatrie_iterator<cgd::cltj::metatrie_index, uint8_t, uint64_t>>;
        xcltj_alg_t alg(q, xcltj_idx, preds, cgd::crpq::execution_strategy::streaming,
                        cgd::rpq::evaluation::nodewise, cgd::rpq::reachability_mode::bidirectional);
        result_sink results;
        REQUIRE(alg.join(results) == cgd::query::completion::complete);
        REQUIRE(results.tuples.empty());
    }
}

namespace {

template <class RingIndex, class RingIterator>
void verify_ring_iterator_supports(std::vector<cgd::rdf::triple> data) {
    RingIndex index(data);
    cgd::ltj::triple_pattern pattern;
    pattern.var_s(0);
    pattern.var_p(1);
    pattern.var_o(2);

    const std::vector<uint64_t> probes{0, 1, 2, 3, 10, 11, 12, 20, 21, 99};

    auto check_at_current_level = [&](RingIterator& it, uint8_t var) {
        for (const uint64_t c : probes) {
            const bool expected = (c != 0) && (it.leap(var, c) == c);
            it.leap_done();
            REQUIRE(it.supports(var, c) == expected);
        }
    };

    RingIterator it(&pattern, &index);
    REQUIRE_FALSE(it.is_empty());

    // Level 0: S, P, O
    for (uint8_t v = 0; v < 3; ++v) {
        check_at_current_level(it, v);
    }

    // Level 1 and Level 2 across all 6 variable orders
    const std::array<std::array<uint8_t, 3>, 6> orders{{
        {0, 1, 2},
        {0, 2, 1},
        {1, 0, 2},
        {1, 2, 0},
        {2, 0, 1},
        {2, 1, 0},
    }};
    const std::array<uint64_t, 3> anchor_vals{10, 1, 11};
    for (const auto& ord : orders) {
        it.down(ord[0], anchor_vals[ord[0]]);
        check_at_current_level(it, ord[1]);
        check_at_current_level(it, ord[2]);

        it.down(ord[1], anchor_vals[ord[1]]);
        check_at_current_level(it, ord[2]);
        it.up(ord[1]);

        it.up(ord[0]);
    }
}

} // namespace

TEST_CASE("Ring iterators supports() matches leap() across all levels and directions", "[crpq][ring][supports]") {
    auto data = graph();
    SECTION("standard Ring") {
        verify_ring_iterator_supports<cgd::ring::index<>, cgd::ring::iterator<cgd::ring::index<>, uint8_t, uint64_t>>(data);
    }
    SECTION("byte Ring") {
        verify_ring_iterator_supports<cgd::ring::byte_index,
                                      cgd::ring::iterator<cgd::ring::byte_index, uint8_t, uint64_t>>(data);
    }
    SECTION("standard uRing") {
        verify_ring_iterator_supports<
            cgd::ring::unidirectional_index<>,
            cgd::ring::unidirectional_iterator<cgd::ring::unidirectional_index<>, uint8_t, uint64_t>>(data);
    }
    SECTION("byte uRing") {
        verify_ring_iterator_supports<
            cgd::ring::byte_unidirectional_index,
            cgd::ring::unidirectional_iterator<cgd::ring::byte_unidirectional_index, uint8_t, uint64_t>>(data);
    }
}

TEST_CASE("RPQ producer validates candidates against Ring triple cursors including repeated S/O",
          "[crpq][join][ring][supports]") {
    std::vector<cgd::rdf::triple> data{
        {10, 1, 11},
        {11, 1, 12},
        {12, 1, 13},
        {11, 2, 99},
        {13, 2, 99},
        {12, 3, 12},
        {13, 3, 14},
    };
    const cgd::rpq::automaton::predicate_map_type preds{{"<p>", 1}, {"<q>", 2}, {"<r>", 3}};

    cgd::crpq::query q{
        cgd::crpq::path_pattern{constant(10), "(<p>)+", variable(0)},
        triple(variable(0), 2, variable(1)),
        triple(variable(0), 3, variable(0)),
    };

    cgd::cltj::index cltj_idx(data);
    using cltj_alg_t = cgd::crpq::algorithm<cgd::cltj::index, cgd::cltj::iterator<cgd::cltj::index, uint8_t, uint64_t>>;
    cltj_alg_t cltj_alg(q, cltj_idx, preds);
    result_sink expected_sink;
    REQUIRE(cltj_alg.join(expected_sink) == cgd::query::completion::complete);
    const auto expected = normalize(std::move(expected_sink.tuples));
    REQUIRE(expected.empty()); // Only node 12 has (12, 3, 12), and 12 has no predicate 2; let's also test without (x,3,x)

    cgd::crpq::query q_match{
        cgd::crpq::path_pattern{constant(10), "(<p>)+", variable(0)},
        triple(variable(0), 2, variable(1)),
    };
    cltj_alg_t cltj_match_alg(q_match, cltj_idx, preds);
    result_sink expected_match_sink;
    REQUIRE(cltj_match_alg.join(expected_match_sink) == cgd::query::completion::complete);
    const auto expected_match = normalize(std::move(expected_match_sink.tuples));
    REQUIRE(expected_match == std::vector<tuple_type>{{{0, 11}, {1, 99}}, {{0, 13}, {1, 99}}});

    auto check_ring = [&](auto& idx, auto tag) {
        using idx_t = std::decay_t<decltype(idx)>;
        using it_t = decltype(tag);
        using alg_t = cgd::crpq::algorithm<idx_t, it_t>;

        alg_t alg1(q, idx, preds);
        result_sink r1;
        REQUIRE(alg1.join(r1) == cgd::query::completion::complete);
        REQUIRE(normalize(std::move(r1.tuples)) == expected);

        alg_t alg2(q_match, idx, preds);
        result_sink r2;
        REQUIRE(alg2.join(r2) == cgd::query::completion::complete);
        REQUIRE(normalize(std::move(r2.tuples)) == expected_match);
    };

    {
        cgd::ring::index<> idx(data);
        check_ring(idx, cgd::ring::iterator<cgd::ring::index<>, uint8_t, uint64_t>{});
    }
    {
        cgd::ring::byte_index idx(data);
        check_ring(idx, cgd::ring::iterator<cgd::ring::byte_index, uint8_t, uint64_t>{});
    }
    {
        cgd::ring::unidirectional_index<> idx(data);
        check_ring(idx, cgd::ring::unidirectional_iterator<cgd::ring::unidirectional_index<>, uint8_t, uint64_t>{});
    }
    {
        cgd::ring::byte_unidirectional_index idx(data);
        check_ring(idx,
                   cgd::ring::unidirectional_iterator<cgd::ring::byte_unidirectional_index, uint8_t, uint64_t>{});
    }
}


