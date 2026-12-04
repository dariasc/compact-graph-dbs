#include <catch2/catch_test_macros.hpp>

#include <cgd/ring/storage/bwt.hpp>
#include <cgd/ring/storage/byte_bwt.hpp>
#include <cgd/ring/storage/hybrid_bwt.hpp>
#include <cgd/ring/storage/interval.hpp>

#include <algorithm>
#include <random>
#include <set>
#include <sstream>
#include <vector>

template <class tested_bwt_type>
void run_bwt_differential_test(const std::string& bwt_name) {
    INFO("Testing BWT: " << bwt_name);
    const size_t N = 5000;
    const uint64_t sigma = 3000;
    std::mt19937_64 rng(42);
    std::uniform_int_distribution<uint64_t> dist(1, sigma);

    sdsl::int_vector<> L(N + 1);
    L[0] = 0; // Sentinel at 0
    std::vector<uint64_t> counts(sigma + 2, 0);
    for (size_t i = 1; i <= N; ++i) {
        uint64_t v = dist(rng);
        L[i] = v;
        counts[v]++;
    }

    std::vector<uint64_t> C;
    C.push_back(0); // Sentinel
    uint64_t cur = 1;
    C.push_back(cur);
    for (size_t c = 2; c <= sigma; ++c) {
        cur += counts[c - 1];
        C.push_back(cur);
    }
    C.push_back(N + 1);

    cgd::ring::bwt<> standard_bwt(L, C);
    tested_bwt_type test_bwt(L, C);

    // Access operator[]
    for (size_t i = 0; i <= N; ++i) {
        REQUIRE(test_bwt[i] == standard_bwt[i]);
    }

    // Rank and LF mapping
    for (size_t pos : {0UL, 1UL, 10UL, 100UL, 500UL, 1000UL, 2500UL, N - 1, N}) {
        for (uint64_t val : {1UL, 2UL, 10UL, 100UL, 500UL, 1000UL, sigma / 2, sigma}) {
            REQUIRE(test_bwt.ranky(pos, val) == standard_bwt.ranky(pos, val));
        }
    }

    for (uint64_t sym : {1UL, 2UL, 10UL, 100UL, 500UL, 1000UL, sigma / 2, sigma}) {
        for (uint64_t val : {1UL, 2UL, 10UL, 100UL, 500UL, 1000UL, sigma / 2, sigma}) {
            REQUIRE(test_bwt.rank(sym, val) == standard_bwt.rank(sym, val));
        }
    }

    for (size_t i = 1; i <= 500; ++i) {
        REQUIRE(test_bwt.LF(i) == standard_bwt.LF(i));
    }

    // Inverse select
    for (size_t i = 1; i <= 500; ++i) {
        auto expected = standard_bwt.inverse_select(i);
        auto actual = test_bwt.inverse_select(i);
        REQUIRE(actual.first == expected.first);
        REQUIRE(actual.second == expected.second);
    }

    // Range minimum query
    std::vector<std::pair<size_t, size_t>> intervals = {
        {1, 1}, {1, 5}, {10, 20}, {100, 200}, {500, 1500}, {1, N}
    };
    for (const auto& [l, r] : intervals) {
        REQUIRE(test_bwt.min_in_range(l, r) == standard_bwt.min_in_range(l, r));
    }

    // Range next value (stateless and bwt_interval cached sweep)
    std::vector<std::pair<size_t, size_t>> rnv_intervals = {
        {1, 1}, {1, 5}, {1, 10}, {50, 150}, {200, 500}, {1000, 2000}, {N - 4, N}
    };
    for (const auto& [l, r] : rnv_intervals) {
        for (uint64_t x : {1UL, 10UL, 100UL, 500UL, 1000UL, 2000UL, sigma}) {
            REQUIRE(test_bwt.range_next_value(x, l, r) == standard_bwt.range_next_value(x, l, r));
        }
        cgd::ring::bwt_interval iv(l, r);
        uint64_t x = 1;
        while (true) {
            uint64_t act = (x == 1) ? iv.begin(test_bwt) : iv.next_value(x, test_bwt);
            uint64_t exp = standard_bwt.range_next_value(x, l, r);
            REQUIRE(act == exp);
            if (act == 0) break;
            auto b_act = iv.backward_step(act, test_bwt);
            auto b_exp = test_bwt.backward_step(l, r, act);
            REQUIRE(b_act == b_exp);
            x = act + 1;
        }
    }

    // All values in range
    for (const auto& [l, r] : std::vector<std::pair<size_t, size_t>>{{10, 30}, {100, 150}}) {
        auto actual = test_bwt.values_in_range(l, r);
        std::set<uint64_t> expected_set;
        for (size_t i = l; i <= r; ++i) expected_set.insert(L[i]);
        std::vector<uint64_t> expected(expected_set.begin(), expected_set.end());
        REQUIRE(actual == expected);
    }

    // Backward step
    for (size_t l : {10UL, 50UL, 100UL, 500UL}) {
        size_t r = l + 50;
        for (uint64_t val : {1UL, 5UL, 50UL, 100UL, 500UL}) {
            auto exp = standard_bwt.backward_step(l, r, val);
            auto act = test_bwt.backward_step(l, r, val);
            const bool exp_empty = (exp.first > exp.second) || (exp.second == std::numeric_limits<uint64_t>::max());
            if (exp_empty) {
                REQUIRE((act.first > act.second || act.second == std::numeric_limits<uint64_t>::max()));
            } else {
                REQUIRE(act == exp);
            }
        }
    }

    // Serialization round-trip
    std::stringstream ss;
    test_bwt.serialize(ss);

    tested_bwt_type loaded_bwt;
    loaded_bwt.load(ss);

    for (size_t i = 0; i <= 200; ++i) {
        REQUIRE(loaded_bwt[i] == test_bwt[i]);
        REQUIRE(loaded_bwt.inverse_select(i) == test_bwt.inverse_select(i));
    }
}

TEST_CASE("byte_bwt matches standard SDSL BWT contract", "[ring][multiary][byte][differential]") {
    run_bwt_differential_test<cgd::ring::byte_bwt<>>("byte_bwt");
}

TEST_CASE("compressed_byte_bwt matches standard SDSL BWT contract", "[ring][multiary][byte][cb-ring][differential]") {
    run_bwt_differential_test<cgd::ring::compressed_byte_bwt>("compressed_byte_bwt");
}

TEST_CASE("hybrid_bwt matches standard SDSL BWT contract", "[ring][multiary][hybrid][differential]") {
    run_bwt_differential_test<cgd::ring::hybrid_bwt<>>("hybrid_bwt");
}
