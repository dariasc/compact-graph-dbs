#ifndef TEST_SUPPORT_HPP
#define TEST_SUPPORT_HPP

#include <algorithm>
#include <cstdint>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include <cgd/cltj/detail/index_builder.hpp>
#include <cgd/cltj/index/metatrie.hpp>
#include <cgd/cltj/index/dynamic_metatrie.hpp>
#include <cgd/cltj/index/dynamic.hpp>
#include <cgd/cltj/index/compact.hpp>
#include <cgd/ring/index.hpp>
#include <cgd/ring/unidirectional_index.hpp>
#include <cgd/ltj/algorithm.hpp>
#include <cgd/cltj/query/dynamic_iterator.hpp>
#include <cgd/cltj/query/iterator.hpp>
#include <cgd/cltj/query/metatrie_iterator.hpp>
#include <cgd/cltj/query/dynamic_metatrie_iterator.hpp>
#include <cgd/ring/query/iterator.hpp>
#include <cgd/ring/query/unidirectional_iterator.hpp>
#include <cgd/ring/query/adaptive_intersection.hpp>
#include <cgd/ring/query/simple_intersection.hpp>
#include <cgd/ring/query/traits.hpp>
#include <cgd/rdf/types.hpp>
#include <cgd/cltj/trie/compact.hpp>
#include <cgd/cltj/trie/dynamic.hpp>
#include <cgd/rdf/parse.hpp>
#include <cgd/ltj/veo/adaptive.hpp>
#include <cgd/ltj/veo/simple.hpp>

namespace test_support {

using binding_type = std::vector<std::pair<uint8_t, uint64_t>>;
using result_type = std::vector<binding_type>;
inline constexpr uint64_t ring_intersection_depth = 2;

inline std::vector<cgd::rdf::triple> motif_graph() {
    return {{1, 1, 1}, {1, 1, 2}, {2, 1, 3}, {3, 1, 1}, {1, 2, 4}, {2, 2, 4},
            {3, 2, 5}, {1, 3, 6}, {2, 3, 6}, {3, 3, 6}, {7, 3, 8}};
}

inline result_type normalize(result_type results) {
    for (auto& binding : results) {
        std::sort(binding.begin(), binding.end());
    }
    std::sort(results.begin(), results.end());
    return results;
}

template <class Value> class vector_sink {
  public:
    std::vector<Value> values;

    void add(const Value& value) {
        values.push_back(value);
    }

    uint64_t size() const {
        return values.size();
    }
};

template <class Iterator, class Veo, class Index>
result_type run_query_on_index(Index& index, const std::string& query_string) {
    auto query = cgd::rdf::ids::get_query(query_string);
    cgd::ltj::algorithm<Iterator, Veo> algorithm(&query, &index);
    vector_sink<typename cgd::ltj::algorithm<Iterator, Veo>::tuple_type> sink;
    algorithm.join(sink);
    return normalize(std::move(sink.values));
}

template <class Index, class Iterator, class Veo> result_type run_query(const std::string& query_string) {
    auto data = motif_graph();
    Index index(data);
    return run_query_on_index<Iterator, Veo>(index, query_string);
}

template <class Index, class Iterator, class Veo>
result_type run_query_on_data(std::vector<cgd::rdf::triple> data, const std::string& query_string) {
    Index index(data);
    return run_query_on_index<Iterator, Veo>(index, query_string);
}

template <class Index, class Iterator, class Veo> bool round_trip_preserves_query(const std::string& query_string) {
    auto data = motif_graph();
    Index index(data);
    auto expected = run_query_on_index<Iterator, Veo>(index, query_string);

    std::stringstream stream(std::ios::in | std::ios::out | std::ios::binary);
    index.serialize(stream);
    stream.seekg(0);

    Index loaded;
    loaded.load(stream);
    return run_query_on_index<Iterator, Veo>(loaded, query_string) == expected;
}

template <class Index, class Iterator, class Veo> bool copy_and_move_preserve_query(const std::string& query_string) {
    auto data = motif_graph();
    Index index(data);
    auto expected = run_query_on_index<Iterator, Veo>(index, query_string);

    Index copied(index);
    if (run_query_on_index<Iterator, Veo>(copied, query_string) != expected) {
        return false;
    }

    Index copy_assigned;
    copy_assigned = index;
    if (run_query_on_index<Iterator, Veo>(copy_assigned, query_string) != expected) {
        return false;
    }

    Index moved(std::move(copied));
    if (run_query_on_index<Iterator, Veo>(moved, query_string) != expected) {
        return false;
    }

    Index move_assigned;
    move_assigned = std::move(copy_assigned);
    return run_query_on_index<Iterator, Veo>(move_assigned, query_string) == expected;
}

struct variant_result {
    std::string name;
    result_type result;
};

inline std::vector<variant_result> run_all_variants(const std::string& query) {
    using static_full_iterator = cgd::cltj::iterator<cgd::cltj::index, uint8_t, uint64_t>;
    using static_meta_iterator = cgd::cltj::metatrie_iterator<cgd::cltj::metatrie_index, uint8_t, uint64_t>;
    using dynamic_full_iterator = cgd::cltj::dynamic_iterator<cgd::cltj::dynamic_index, uint8_t, uint64_t>;
    using dynamic_meta_iterator = cgd::cltj::dynamic_metatrie_iterator<cgd::cltj::dynamic_metatrie_index, uint8_t, uint64_t>;
    using ring_iterator = cgd::ring::iterator<cgd::ring::index<>, uint8_t, uint64_t>;
    using compact_ring_iterator = cgd::ring::iterator<cgd::ring::compressed_index, uint8_t, uint64_t>;
    using select_ring_iterator = cgd::ring::iterator<cgd::ring::plain_index, uint8_t, uint64_t>;
    using uring_iterator = cgd::ring::unidirectional_iterator<cgd::ring::unidirectional_index<>, uint8_t, uint64_t>;
    using compact_uring_iterator = cgd::ring::unidirectional_iterator<cgd::ring::compressed_unidirectional_index, uint8_t, uint64_t>;

    std::vector<variant_result> results;
    results.push_back({"static-full/adaptive",
                       run_query<cgd::cltj::index, static_full_iterator,
                                 cgd::ltj::veo::adaptive<static_full_iterator, cgd::ltj::util::trait_size>>(query)});
    results.push_back(
        {"static-full/global", run_query<cgd::cltj::index, static_full_iterator,
                                         cgd::ltj::veo::simple<static_full_iterator, cgd::ltj::util::trait_size>>(query)});
    results.push_back({"static-meta/adaptive",
                       run_query<cgd::cltj::metatrie_index, static_meta_iterator,
                                 cgd::ltj::veo::adaptive<static_meta_iterator, cgd::ltj::util::trait_size>>(query)});
    results.push_back(
        {"static-meta/global", run_query<cgd::cltj::metatrie_index, static_meta_iterator,
                                         cgd::ltj::veo::simple<static_meta_iterator, cgd::ltj::util::trait_size>>(query)});
    results.push_back({"dynamic-full/adaptive",
                       run_query<cgd::cltj::dynamic_index, dynamic_full_iterator,
                                 cgd::ltj::veo::adaptive<dynamic_full_iterator, cgd::ltj::util::trait_size>>(query)});
    results.push_back(
        {"dynamic-full/global", run_query<cgd::cltj::dynamic_index, dynamic_full_iterator,
                                          cgd::ltj::veo::simple<dynamic_full_iterator, cgd::ltj::util::trait_size>>(query)});
    results.push_back({"dynamic-meta/adaptive",
                       run_query<cgd::cltj::dynamic_metatrie_index, dynamic_meta_iterator,
                                 cgd::ltj::veo::adaptive<dynamic_meta_iterator, cgd::ltj::util::trait_size>>(query)});
    results.push_back(
        {"dynamic-meta/global", run_query<cgd::cltj::dynamic_metatrie_index, dynamic_meta_iterator,
                                          cgd::ltj::veo::simple<dynamic_meta_iterator, cgd::ltj::util::trait_size>>(query)});
    results.push_back(
        {"ring/adaptive",
         run_query<cgd::ring::index<>, ring_iterator, cgd::ltj::veo::adaptive<ring_iterator, cgd::ring::util::trait_size>>(query)});
    results.push_back(
        {"iring/global",
         run_query<
             cgd::ring::index<>, ring_iterator,
             cgd::ring::veo::simple_intersection<ring_iterator, cgd::ring::util::trait_intersect<ring_intersection_depth>>>(
             query)});
    results.push_back(
        {"iring/adaptive",
         run_query<
             cgd::ring::index<>, ring_iterator,
             cgd::ring::veo::adaptive_intersection<ring_iterator, cgd::ring::util::trait_intersect<ring_intersection_depth>>>(
             query)});
    results.push_back({"compact-ring/adaptive",
                       run_query<cgd::ring::compressed_index, compact_ring_iterator,
                                 cgd::ltj::veo::adaptive<compact_ring_iterator, cgd::ring::util::trait_size>>(query)});
    results.push_back(
        {"compact-iring/global",
         run_query<cgd::ring::compressed_index, compact_ring_iterator,
                   cgd::ring::veo::simple_intersection<compact_ring_iterator,
                                                      cgd::ring::util::trait_intersect<ring_intersection_depth>>>(query)});
    results.push_back(
        {"compact-iring/adaptive",
         run_query<cgd::ring::compressed_index, compact_ring_iterator,
                   cgd::ring::veo::adaptive_intersection<compact_ring_iterator,
                                                        cgd::ring::util::trait_intersect<ring_intersection_depth>>>(query)});
    results.push_back({"ring-select/adaptive",
                       run_query<cgd::ring::plain_index, select_ring_iterator,
                                 cgd::ltj::veo::adaptive<select_ring_iterator, cgd::ring::util::trait_size>>(query)});
    results.push_back(
        {"iring-select/global",
         run_query<cgd::ring::plain_index, select_ring_iterator,
                   cgd::ring::veo::simple_intersection<select_ring_iterator,
                                                      cgd::ring::util::trait_intersect<ring_intersection_depth>>>(query)});
    results.push_back(
        {"iring-select/adaptive",
         run_query<cgd::ring::plain_index, select_ring_iterator,
                   cgd::ring::veo::adaptive_intersection<select_ring_iterator,
                                                        cgd::ring::util::trait_intersect<ring_intersection_depth>>>(query)});
    results.push_back(
        {"uring/adaptive",
         run_query<cgd::ring::unidirectional_index<>, uring_iterator, cgd::ltj::veo::adaptive<uring_iterator, cgd::ring::util::trait_size>>(
             query)});
    results.push_back(
        {"iuring/global",
         run_query<cgd::ring::unidirectional_index<>, uring_iterator,
                   cgd::ring::veo::simple_intersection<
                       uring_iterator, cgd::ring::util::trait_intersect_unidirectional<ring_intersection_depth>>>(query)});
    results.push_back(
        {"iuring/adaptive",
         run_query<cgd::ring::unidirectional_index<>, uring_iterator,
                   cgd::ring::veo::adaptive_intersection<
                       uring_iterator, cgd::ring::util::trait_intersect_unidirectional<ring_intersection_depth>>>(query)});
    results.push_back({"compact-uring/adaptive",
                       run_query<cgd::ring::compressed_unidirectional_index, compact_uring_iterator,
                                 cgd::ltj::veo::adaptive<compact_uring_iterator, cgd::ring::util::trait_size>>(query)});
    results.push_back(
        {"compact-iuring/global",
         run_query<cgd::ring::compressed_unidirectional_index, compact_uring_iterator,
                   cgd::ring::veo::simple_intersection<
                       compact_uring_iterator, cgd::ring::util::trait_intersect_unidirectional<ring_intersection_depth>>>(
             query)});
    results.push_back(
        {"compact-iuring/adaptive",
         run_query<cgd::ring::compressed_unidirectional_index, compact_uring_iterator,
                   cgd::ring::veo::adaptive_intersection<
                       compact_uring_iterator, cgd::ring::util::trait_intersect_unidirectional<ring_intersection_depth>>>(
             query)});
    return results;
}

inline cgd::ltj::triple_pattern all_variable_pattern() {
    cgd::ltj::triple_pattern pattern;
    pattern.var_s(0);
    pattern.var_p(1);
    pattern.var_o(2);
    return pattern;
}

template <class Trie> std::vector<uint64_t> children_values(const Trie& trie, uint64_t node) {
    const auto count = trie.children(node);
    const auto first = trie.first_child(node);
    std::vector<uint64_t> values;
    for (uint64_t i = first; i < first + count; ++i) {
        values.push_back(trie.seq[i]);
    }
    return values;
}

} // namespace test_support

#endif // TEST_SUPPORT_HPP
