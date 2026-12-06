#include <catch2/catch_test_macros.hpp>

#include <cgd/ring/storage/byte_level.hpp>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <random>
#include <set>
#include <sstream>
#include <vector>

using cgd::ring::detail::BidirectionalByteRank;
using cgd::ring::detail::CompressedByteRank;

namespace {

template <size_t B_SIZE = 4096>
void verify_against_reference(const std::vector<uint8_t>& input, uint64_t seed, size_t num_queries) {
    BidirectionalByteRank<2048, 65536> ref;
    CompressedByteRank<B_SIZE, 65536> cmp;
    ref.build(input);
    cmp.build(input);

    const size_t n = input.size();
    REQUIRE(cmp.n == n);

    // 1. Access (full scan for small inputs, sampled + boundaries for large)
    if (n <= 10000) {
        for (size_t i = 0; i < n; ++i) {
            REQUIRE(cmp.access(i) == ref.access(i));
        }
    } else {
        std::mt19937_64 rng_acc(seed ^ 0x1111);
        for (size_t i = 0; i < 4096; ++i) {
            size_t idx = rng_acc() % n;
            REQUIRE(cmp.access(idx) == ref.access(idx));
        }
        // Check around block and superblock boundaries
        for (size_t b = 0; b * B_SIZE < n; ++b) {
            size_t base = b * B_SIZE;
            REQUIRE(cmp.access(base) == ref.access(base));
            if (base > 0) REQUIRE(cmp.access(base - 1) == ref.access(base - 1));
            if (base + B_SIZE / 2 < n) REQUIRE(cmp.access(base + B_SIZE / 2) == ref.access(base + B_SIZE / 2));
        }
        REQUIRE(cmp.access(n - 1) == ref.access(n - 1));
    }

    // 2. Serialization round-trip
    std::stringstream ss;
    size_t written = cmp.serialize(ss);
    REQUIRE(written > 0);
    CompressedByteRank<B_SIZE, 65536> loaded;
    loaded.load(ss);
    REQUIRE(loaded.n == cmp.n);
    REQUIRE(loaded.sigma == cmp.sigma);
    REQUIRE(loaded.blk_rel_meta == cmp.blk_rel_meta);
    REQUIRE(loaded.sb_payload_off == cmp.sb_payload_off);
    REQUIRE(loaded.payload == cmp.payload);

    // Collect symbol totals for select testing
    std::array<uint32_t, 256> totals{};
    for (uint8_t v : input) totals[v]++;

    std::mt19937_64 rng(seed);
    auto rand_sym = [&]() -> uint8_t {
        if ((rng() & 3) == 0 && n > 0) return input[rng() % n];
        return static_cast<uint8_t>(rng() & 0xFF);
    };

    // 3. rank, rank_pair, count_in_slice, select, simd_scan_min_ge, collect_present_bytes
    for (size_t q = 0; q < num_queries; ++q) {
        uint8_t c = rand_sym();
        size_t idx = (n == 0) ? 0 : (rng() % (n + 1));
        REQUIRE(loaded.rank(c, idx) == ref.rank(c, idx));

        if (n > 0) {
            size_t a = rng() % n;
            size_t b = rng() % n;
            if (a > b) std::swap(a, b);
            if ((q & 7) == 0) b = std::min(n - 1, a + (rng() % 128));

            REQUIRE(loaded.count_in_slice(a, b, c) == ref.rank(c, b + 1) - ref.rank(c, a));
            REQUIRE(loaded.rank_pair(c, a, b + 1) == ref.rank_pair(c, a, b + 1));
            REQUIRE(loaded.simd_scan_min_ge(a, b, c) == ref.simd_scan_min_ge(a, b, c));

            if ((q & 3) == 0) {
                uint64_t p_ref[4], p_cmp[4];
                ref.collect_present_bytes(a, b, p_ref);
                loaded.collect_present_bytes(a, b, p_cmp);
                for (int w = 0; w < 4; ++w) REQUIRE(p_cmp[w] == p_ref[w]);
            }

            if ((q & 15) == 0) {
                uint32_t h_ref[256] = {}, h_cmp[256] = {};
                ref.count_histogram_in_slice(a, b, h_ref);
                loaded.count_histogram_in_slice(a, b, h_cmp);
                for (int s = 0; s < 256; ++s) REQUIRE(h_cmp[s] == h_ref[s]);

                uint64_t b_ref[8] = {}, b_cmp[8] = {};
                size_t shift = (rng() % 3) + 5; // 5, 6, 7
                size_t nb = size_t(1) << (8 - shift);
                ref.count_buckets_in_slice(a, b, shift, nb, b_ref);
                loaded.count_buckets_in_slice(a, b, shift, nb, b_cmp);
                for (size_t k = 0; k < nb; ++k) REQUIRE(b_cmp[k] == b_ref[k]);
            }
        }

        // select (in-range and out-of-range)
        if (totals[c] > 0) {
            size_t k = rng() % totals[c];
            REQUIRE(loaded.select(c, k) == ref.select(c, k));
        }
        REQUIRE(loaded.select(c, totals[c]) == ref.select(c, totals[c]));
    }

    // 4. rank_all_at at boundaries and random positions
    std::vector<size_t> rank_all_pts = {0, n};
    if (n > 0) {
        rank_all_pts.push_back(1);
        rank_all_pts.push_back(n - 1);
        for (size_t b = 0; b * B_SIZE <= n; ++b) {
            rank_all_pts.push_back(b * B_SIZE);
            if (b * B_SIZE + B_SIZE / 2 <= n) rank_all_pts.push_back(b * B_SIZE + B_SIZE / 2);
            if (b * B_SIZE + B_SIZE / 2 + 1 <= n) rank_all_pts.push_back(b * B_SIZE + B_SIZE / 2 + 1);
        }
        for (size_t i = 0; i < 32; ++i) rank_all_pts.push_back(rng() % (n + 1));
    }
    for (size_t pos : rank_all_pts) {
        uint32_t r_ref[256], r_cmp[256];
        ref.rank_all_at(pos, r_ref);
        loaded.rank_all_at(pos, r_cmp);
        for (int c = 0; c < 256; ++c) {
            REQUIRE(r_cmp[c] == r_ref[c]);
        }
    }

    // 5. find_first_block_cand
    const size_t num_b = (n + B_SIZE - 1) / B_SIZE;
    if (num_b >= 2) {
        for (size_t q = 0; q < 200; ++q) {
            size_t b_s = rng() % (num_b - 1);
            size_t b_e = b_s + 1 + (rng() % (num_b - b_s));
            if (b_e > num_b) b_e = num_b;
            // Only test full blocks where block_count matches range [b_s*B_SIZE, b_e*B_SIZE)
            if (b_e * B_SIZE > n) b_e = n / B_SIZE;
            if (b_s >= b_e) continue;
            uint32_t cs = rng() % 256;
            uint32_t cl = cs + 1 + (rng() % (256 - cs));
            uint32_t got = loaded.find_first_block_cand(b_s, b_e, cs, cl);
            uint32_t expected = cl;
            for (uint32_t c = cs; c < cl; ++c) {
                if (ref.rank(static_cast<uint8_t>(c), b_e * B_SIZE) >
                    ref.rank(static_cast<uint8_t>(c), b_s * B_SIZE)) {
                    expected = c;
                    break;
                }
            }
            REQUIRE(got == expected);
        }
    }
}

} // namespace

TEST_CASE("CompressedByteRank triggers and verifies all 7 block modes", "[ring][cb-ring][modes]") {
    constexpr size_t B = 4096;
    std::mt19937_64 rng(12345);
    std::vector<uint8_t> data;
    data.reserve(B * 8 + 137);

    // Block 0: Mode 0 (Const)
    data.insert(data.end(), B, 42);

    // Block 1: Mode 1 (Top-1 + Esc): 95% symbol 7, 5% random
    for (size_t i = 0; i < B; ++i) {
        data.push_back((rng() % 20 == 0) ? static_cast<uint8_t>(rng() % 256) : uint8_t(7));
    }

    // Block 2: Mode 2 (Top-3 + Esc): 3 symbols uniformly + 2% escapes
    for (size_t i = 0; i < B; ++i) {
        if (rng() % 50 == 0) data.push_back(static_cast<uint8_t>(100 + (rng() % 100)));
        else data.push_back(static_cast<uint8_t>(10 + (rng() % 3)));
    }

    // Block 3: Mode 3 (Top-7 + Esc): 7 symbols uniformly + 2% escapes
    for (size_t i = 0; i < B; ++i) {
        if (rng() % 50 == 0) data.push_back(static_cast<uint8_t>(150 + (rng() % 100)));
        else data.push_back(static_cast<uint8_t>(20 + (rng() % 7)));
    }

    // Block 4: Mode 4 (Top-15 + Esc): 15 symbols uniformly + 2% escapes
    for (size_t i = 0; i < B; ++i) {
        if (rng() % 50 == 0) data.push_back(static_cast<uint8_t>(200 + (rng() % 56)));
        else data.push_back(static_cast<uint8_t>(30 + (rng() % 15)));
    }

    // Block 5: Mode 5 (HRLE): long runs of 20 different symbols (50 copies each)
    for (size_t i = 0; i < B; ++i) {
        data.push_back(static_cast<uint8_t>((i / 50) % 25));
    }

    // Block 6: Mode 6 (Raw): uniform random over 0..255
    for (size_t i = 0; i < B; ++i) {
        data.push_back(static_cast<uint8_t>(rng() & 0xFF));
    }

    // Block 7: Edge case with 255 present (tests finish_min_ge 255 path) + partial tail block
    for (size_t i = 0; i < B + 137; ++i) {
        data.push_back((i % 97 == 0) ? uint8_t(255) : static_cast<uint8_t>(rng() % 12));
    }

    CompressedByteRank<B, 65536> cmp;
    cmp.build(data);

    std::set<uint8_t> observed_modes;
    for (size_t b = 0; b + 1 < cmp.blk_rel_meta.size(); ++b) {
        observed_modes.insert(static_cast<uint8_t>(cmp.blk_rel_meta[b] & 7U));
    }
    // Verify all 6 modes (0..5: Const, Top-1, Top-3, Top-7, SoA-RLE, Raw) were actually exercised!
    for (uint8_t m = 0; m <= 5; ++m) {
        INFO("Checking mode " << int(m));
        REQUIRE(observed_modes.count(m) == 1);
    }

    verify_against_reference<B>(data, 99999, 10000);
}

TEST_CASE("CompressedByteRank boundary sizes and tight alphabets", "[ring][cb-ring][differential]") {
    const std::vector<size_t> sizes = {0, 1, 31, 32, 64, 4095, 4096, 4097, 65535, 65536, 65537};
    const std::vector<uint16_t> alphabets = {1, 2, 16, 22, 64, 256};

    std::mt19937_64 rng(777);
    for (size_t sz : sizes) {
        uint16_t alpha = alphabets[sz % alphabets.size()];
        INFO("Testing size=" << sz << " alpha=" << alpha);
        std::vector<uint8_t> data(sz);
        for (size_t i = 0; i < sz; ++i) {
            if ((i / 4096) % 3 == 0 && alpha > 1) {
                // Skewed block
                data[i] = (rng() % 10 == 0) ? static_cast<uint8_t>(rng() % alpha) : uint8_t(0);
            } else {
                data[i] = static_cast<uint8_t>(rng() % alpha);
            }
        }
        verify_against_reference<4096>(data, 1000 + sz, sz == 0 ? 50 : 1500);
    }
}

TEST_CASE("CompressedByteRank large multi-superblock differential fuzz (100K queries)", "[ring][cb-ring][fuzz]") {
    const size_t n = 200000;
    std::mt19937_64 rng(20261203);
    std::vector<uint8_t> data(n);

    // Mix realistic distributions across ~49 blocks and 4 superblocks
    for (size_t b = 0; b * 4096 < n; ++b) {
        size_t s = b * 4096;
        size_t e = std::min(n, s + 4096);
        switch (b % 7) {
            case 0:
                std::fill(data.begin() + s, data.begin() + e, static_cast<uint8_t>(b % 30));
                break;
            case 1:
                for (size_t i = s; i < e; ++i)
                    data[i] = (rng() % 16 == 0) ? static_cast<uint8_t>(rng() % 40) : uint8_t(3);
                break;
            case 2:
                for (size_t i = s; i < e; ++i)
                    data[i] = (rng() % 25 == 0) ? static_cast<uint8_t>(rng() % 40) : static_cast<uint8_t>(rng() % 3);
                break;
            case 3:
                for (size_t i = s; i < e; ++i)
                    data[i] = (rng() % 25 == 0) ? static_cast<uint8_t>(rng() % 40) : static_cast<uint8_t>(rng() % 7);
                break;
            case 4:
                for (size_t i = s; i < e; ++i)
                    data[i] = (rng() % 25 == 0) ? static_cast<uint8_t>(rng() % 40) : static_cast<uint8_t>(rng() % 15);
                break;
            case 5:
                for (size_t i = s; i < e; ++i)
                    data[i] = static_cast<uint8_t>(((i - s) / 40) % 35);
                break;
            default:
                for (size_t i = s; i < e; ++i)
                    data[i] = static_cast<uint8_t>(rng() % 40);
                break;
        }
    }

    verify_against_reference<4096>(data, 54321, 100000);
}
