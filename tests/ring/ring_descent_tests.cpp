#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <tuple>
#include <vector>

#include <cgd/ring/index.hpp>

namespace {

std::vector<cgd::rdf::triple> graph_data() {
    return {
        {{1, 2, 3}}, {{1, 7, 2}}, {{1, 7, 6}}, {{3, 4, 1}}, {{6, 2, 6}}, {{8, 11, 3}},
    };
}

template <class Index> std::vector<uint64_t> objects_in_interval(Index& index, cgd::ring::bwt_interval interval) {
    std::vector<uint64_t> objects;
    if (interval.empty()) {
        return objects;
    }
    for (auto object = index.min_O_in_SP(interval); object != 0; object = index.next_O_in_SP(interval, object + 1)) {
        objects.push_back(object);
    }
    return objects;
}

template <class Index> std::vector<uint64_t> subjects_in_interval(Index& index, cgd::ring::bwt_interval interval) {
    std::vector<uint64_t> subjects;
    if (interval.empty()) {
        return subjects;
    }
    for (auto subject = index.min_S_in_PO(interval); subject != 0;
         subject = index.next_S_in_PO(interval, subject + 1)) {
        subjects.push_back(subject);
    }
    return subjects;
}

template <class Index> std::vector<uint64_t> predicates_in_interval(Index& index, cgd::ring::bwt_interval interval) {
    std::vector<uint64_t> predicates;
    if (interval.empty()) {
        return predicates;
    }
    for (auto predicate = index.min_P_in_OS(interval); predicate != 0;
         predicate = index.next_P_in_OS(interval, predicate + 1)) {
        predicates.push_back(predicate);
    }
    return predicates;
}

template <class Index> void require_subject_predicate_descent() {
    auto data = graph_data();
    const auto expected_data = data;
    Index index(data);

    for (uint64_t subject = 1; subject <= index.max_s(); ++subject) {
        for (uint64_t predicate = 1; predicate <= index.max_p(); ++predicate) {
            std::vector<uint64_t> expected;
            for (const auto& triple : expected_data) {
                if (std::get<0>(triple) == subject && std::get<1>(triple) == predicate) {
                    expected.push_back(std::get<2>(triple));
                }
            }
            std::sort(expected.begin(), expected.end());
            expected.erase(std::unique(expected.begin(), expected.end()), expected.end());

            auto direct_source = index.down_S(subject);
            REQUIRE(objects_in_interval(index, index.down_S_P(direct_source, subject, predicate)) == expected);

            auto cached_source = index.down_S(subject);
            auto found_p = index.next_P_in_S(cached_source, subject, predicate);
            if (found_p == predicate) {
                REQUIRE(objects_in_interval(index, index.down_S_P(cached_source, subject, predicate)) == expected);
            }
        }
    }
}

template <class Index> void require_predicate_object_descent() {
    auto data = graph_data();
    const auto expected_data = data;
    Index index(data);

    for (uint64_t predicate = 1; predicate <= index.max_p(); ++predicate) {
        for (uint64_t object = 1; object <= index.max_o(); ++object) {
            std::vector<uint64_t> expected;
            for (const auto& triple : expected_data) {
                if (std::get<1>(triple) == predicate && std::get<2>(triple) == object) {
                    expected.push_back(std::get<0>(triple));
                }
            }
            std::sort(expected.begin(), expected.end());
            expected.erase(std::unique(expected.begin(), expected.end()), expected.end());

            auto direct_source = index.down_P(predicate);
            REQUIRE(subjects_in_interval(index, index.down_P_O(direct_source, predicate, object)) == expected);

            auto cached_source = index.down_P(predicate);
            auto found_o = index.next_O_in_P(cached_source, predicate, object);
            if (found_o == object) {
                REQUIRE(subjects_in_interval(index, index.down_P_O(cached_source, predicate, object)) == expected);
            }
        }
    }
}

template <class Index> void require_object_subject_descent() {
    auto data = graph_data();
    const auto expected_data = data;
    Index index(data);

    for (uint64_t object = 1; object <= index.max_o(); ++object) {
        for (uint64_t subject = 1; subject <= index.max_s(); ++subject) {
            std::vector<uint64_t> expected;
            for (const auto& triple : expected_data) {
                if (std::get<2>(triple) == object && std::get<0>(triple) == subject) {
                    expected.push_back(std::get<1>(triple));
                }
            }
            std::sort(expected.begin(), expected.end());
            expected.erase(std::unique(expected.begin(), expected.end()), expected.end());

            auto direct_source = index.down_O(object);
            REQUIRE(predicates_in_interval(index, index.down_O_S(direct_source, object, subject)) == expected);

            auto cached_source = index.down_O(object);
            auto found_s = index.next_S_in_O(cached_source, object, subject);
            if (found_s == subject) {
                REQUIRE(predicates_in_interval(index, index.down_O_S(cached_source, object, subject)) == expected);
            }
        }
    }
}

} // namespace

TEST_CASE("Ring direct subject-predicate descent returns matching objects", "[ring][index]") {
    SECTION("Ring") {
        require_subject_predicate_descent<cgd::ring::index<>>();
    }
    SECTION("compressed Ring") {
        require_subject_predicate_descent<cgd::ring::compressed_index>();
    }
    SECTION("select-backed Ring") {
        require_subject_predicate_descent<cgd::ring::plain_index>();
    }
    SECTION("byte Ring") {
        require_subject_predicate_descent<cgd::ring::byte_index>();
    }
    SECTION("hybrid Ring") {
        require_subject_predicate_descent<cgd::ring::compressed_byte_index>();
    }
}

TEST_CASE("Ring direct predicate-object descent returns matching subjects", "[ring][index]") {
    SECTION("Ring") {
        require_predicate_object_descent<cgd::ring::index<>>();
    }
    SECTION("compressed Ring") {
        require_predicate_object_descent<cgd::ring::compressed_index>();
    }
    SECTION("select-backed Ring") {
        require_predicate_object_descent<cgd::ring::plain_index>();
    }
    SECTION("byte Ring") {
        require_predicate_object_descent<cgd::ring::byte_index>();
    }
    SECTION("hybrid Ring") {
        require_predicate_object_descent<cgd::ring::compressed_byte_index>();
    }
}

TEST_CASE("Ring direct object-subject descent returns matching predicates", "[ring][index]") {
    SECTION("Ring") {
        require_object_subject_descent<cgd::ring::index<>>();
    }
    SECTION("compressed Ring") {
        require_object_subject_descent<cgd::ring::compressed_index>();
    }
    SECTION("select-backed Ring") {
        require_object_subject_descent<cgd::ring::plain_index>();
    }
    SECTION("byte Ring") {
        require_object_subject_descent<cgd::ring::byte_index>();
    }
    SECTION("hybrid Ring") {
        require_object_subject_descent<cgd::ring::compressed_byte_index>();
    }
}
