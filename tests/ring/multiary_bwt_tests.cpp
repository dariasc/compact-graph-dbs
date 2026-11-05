#include <catch2/catch_test_macros.hpp>

#include <cgd/ring/storage/bwt.hpp>
#include <cgd/ring/storage/multiary_bwt.hpp>

#include <algorithm>
#include <random>
#include <set>
#include <sstream>
#include <vector>

TEST_CASE("multiary_wm and multiary_bwt match standard SDSL BWT contract", "[ring][multiary][differential]") {
    // Generate synthetic dataset with realistic alphabet and distribution
    const size_t N = 5000;
    const uint64_t sigma = 3000; // Multi-byte alphabet (requires byte levels)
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
    cgd::ring::multiary_bwt<> multi_bwt(L, C);

    SECTION("Access operator[] agrees on all positions") {
        for (size_t i = 0; i <= N; ++i) {
            REQUIRE(multi_bwt[i] == standard_bwt[i]);
        }
    }

    SECTION("Rank and LF mapping agree across sampled positions and values") {
        for (size_t pos : {0UL, 1UL, 10UL, 100UL, 500UL, 1000UL, 2500UL, N - 1, N}) {
            for (uint64_t val : {1UL, 2UL, 10UL, 100UL, 500UL, 1000UL, sigma / 2, sigma}) {
                REQUIRE(multi_bwt.ranky(pos, val) == standard_bwt.ranky(pos, val));
            }
        }

        for (uint64_t sym : {1UL, 2UL, 10UL, 100UL, 500UL, 1000UL, sigma / 2, sigma}) {
            for (uint64_t val : {1UL, 2UL, 10UL, 100UL, 500UL, 1000UL, sigma / 2, sigma}) {
                REQUIRE(multi_bwt.rank(sym, val) == standard_bwt.rank(sym, val));
            }
        }

        for (size_t i = 1; i <= 500; ++i) {
            REQUIRE(multi_bwt.LF(i) == standard_bwt.LF(i));
        }
    }

    SECTION("Inverse select agrees on all positions") {
        for (size_t i = 1; i <= 500; ++i) {
            auto expected = standard_bwt.inverse_select(i);
            auto actual = multi_bwt.inverse_select(i);
            REQUIRE(actual.first == expected.first);
            REQUIRE(actual.second == expected.second);
        }
    }

    SECTION("Range minimum query agrees on sampled intervals") {
        std::vector<std::pair<size_t, size_t>> intervals = {
            {1, 1}, {1, 5}, {10, 20}, {100, 200}, {500, 1500}, {1, N}
        };
        for (const auto& [l, r] : intervals) {
            REQUIRE(multi_bwt.min_in_range(l, r) == standard_bwt.min_in_range(l, r));
        }
    }

    SECTION("Range next value agrees on sampled queries") {
        std::vector<std::pair<size_t, size_t>> intervals = {
            {1, 10}, {50, 150}, {200, 500}, {1000, 2000}
        };
        for (const auto& [l, r] : intervals) {
            for (uint64_t x : {1UL, 10UL, 100UL, 500UL, 1000UL, 2000UL, sigma}) {
                REQUIRE(multi_bwt.range_next_value(x, l, r) == standard_bwt.range_next_value(x, l, r));
            }
        }
    }

    SECTION("All values in range matches distinct sorted values") {
        for (const auto& [l, r] : std::vector<std::pair<size_t, size_t>>{{10, 30}, {100, 150}}) {
            auto actual = multi_bwt.values_in_range(l, r);
            std::set<uint64_t> expected_set;
            for (size_t i = l; i <= r; ++i) expected_set.insert(L[i]);
            std::vector<uint64_t> expected(expected_set.begin(), expected_set.end());
            REQUIRE(actual == expected);
        }
    }

    SECTION("Backward step agrees across intervals") {
        for (size_t l : {10UL, 50UL, 100UL, 500UL}) {
            size_t r = l + 50;
            for (uint64_t val : {1UL, 5UL, 50UL, 100UL, 500UL}) {
                auto exp = standard_bwt.backward_step(l, r, val);
                auto act = multi_bwt.backward_step(l, r, val);
                REQUIRE(act == exp);
            }
        }
    }

    SECTION("Serialization round-trip preserves state") {
        std::stringstream ss;
        multi_bwt.serialize(ss);

        cgd::ring::multiary_bwt<> loaded_bwt;
        loaded_bwt.load(ss);

        for (size_t i = 0; i <= 200; ++i) {
            REQUIRE(loaded_bwt[i] == multi_bwt[i]);
            REQUIRE(loaded_bwt.inverse_select(i) == multi_bwt.inverse_select(i));
        }
    }
}
