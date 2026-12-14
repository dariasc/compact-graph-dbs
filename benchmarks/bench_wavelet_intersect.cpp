/*
 * bench_wavelet_intersect.cpp
 *
 * Benchmarks production cgd::ring::for_each_wavelet_intersect (AVX2 SIMD)
 * against b-ring/cb-ring cached leapfrog and naive parallel wavelet descent
 * on a single byte_bwt loaded from a .b-ring or .cb-ring index file.
 */

#include <cgd/ring/storage/interval.hpp>
#include <cgd/ring/storage/byte_bwt.hpp>
#include <cgd/ring/query/wavelet_intersect.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

static double current_rss_gib() {
    std::ifstream f("/proc/self/status");
    std::string line;
    while (std::getline(f, line)) {
        if (line.rfind("VmRSS:", 0) == 0) {
            size_t kb = 0;
            std::sscanf(line.c_str(), "VmRSS: %zu kB", &kb);
            return static_cast<double>(kb) / (1024.0 * 1024.0);
        }
    }
    return 0.0;
}

template <class BwtT, class Callback>
static void intersect_leap_cached(BwtT& bwt,
                                  const std::vector<std::pair<uint64_t, uint64_t>>& raw_intervals,
                                  Callback&& cb) {
    const size_t k = raw_intervals.size();
    if (k == 0) return;

    std::vector<cgd::ring::bwt_interval> ivs;
    ivs.reserve(k);
    for (const auto& [l, r] : raw_intervals) {
        if (l > r) return;
        ivs.emplace_back(l, r);
    }

    std::sort(ivs.begin(), ivs.end(), [](const auto& a, const auto& b) {
        return a.size() < b.size();
    });

    if (k == 1) {
        bwt.for_each_value_in_range(ivs[0].left(), ivs[0].right(), [&](uint64_t v) {
            cb(v);
            return true;
        });
        return;
    }

    auto seek_after_first = [&](uint64_t candidate) -> uint64_t {
        size_t idx = 1;
        size_t matching = 0;
        while (idx < k) {
            if (idx == matching) {
                ++idx;
                continue;
            }
            const uint64_t next = ivs[idx].next_value(candidate, bwt);
            if (next == 0) return 0;
            if (next == candidate) {
                ++idx;
            } else {
                matching = idx;
                idx = 0;
                candidate = next;
            }
        }
        return candidate;
    };

    uint64_t cand = ivs[0].begin(bwt);
    if (cand == 0) return;
    cand = seek_after_first(cand);
    while (cand != 0) {
        cb(cand);
        uint64_t next = ivs[0].next_value(cand + 1, bwt);
        if (next == 0) break;
        cand = seek_after_first(next);
    }
}

struct NaiveWorkspace {
    std::vector<uint64_t> child_l[8];
    std::vector<uint64_t> child_r[8];
    void ensure(size_t k) {
        for (int d = 0; d < 8; ++d) {
            if (child_l[d].size() < 256 * k) {
                child_l[d].resize(256 * k);
                child_r[d].resize(256 * k);
            }
        }
    }
};

template <class WmT, class Callback>
static void intersect_wavelet_naive_rec(const WmT& wm, int d, size_t k,
                                        const uint64_t* L, const uint64_t* R,
                                        uint64_t prefix, NaiveWorkspace& ws, Callback& cb) {
    const auto& lvl = wm.byte_levels[d];
    uint64_t common[4];
    lvl.index.collect_present_bytes(L[0], R[0], common);
    for (size_t i = 1; i < k; ++i) {
        uint64_t p[4];
        lvl.index.collect_present_bytes(L[i], R[i], p);
        common[0] &= p[0];
        common[1] &= p[1];
        common[2] &= p[2];
        common[3] &= p[3];
        if ((common[0] | common[1] | common[2] | common[3]) == 0) return;
    }

    if (d + 1 == wm.k_byte) {
        for (int w = 0; w < 4; ++w) {
            uint64_t mask = common[w];
            while (mask) {
                int bit = __builtin_ctzll(mask);
                cb((prefix << 8) | static_cast<uint8_t>(w * 64 + bit));
                mask &= mask - 1;
            }
        }
        return;
    }

    uint8_t syms[256];
    int m = 0;
    for (int w = 0; w < 4; ++w) {
        uint64_t mask = common[w];
        while (mask) {
            int bit = __builtin_ctzll(mask);
            syms[m++] = static_cast<uint8_t>(w * 64 + bit);
            mask &= mask - 1;
        }
    }

    uint64_t* cl = ws.child_l[d].data();
    uint64_t* cr = ws.child_r[d].data();

    for (size_t i = 0; i < k; ++i) {
        if (m >= 8) {
            alignas(32) uint32_t rl[256], rr[256];
            lvl.index.rank_all_at(L[i], rl);
            lvl.index.rank_all_at(R[i] + 1, rr);
            for (int t = 0; t < m; ++t) {
                uint8_t b = syms[t];
                cl[t * k + i] = lvl.C[b] + rl[b];
                cr[t * k + i] = lvl.C[b] + rr[b] - 1;
            }
        } else {
            for (int t = 0; t < m; ++t) {
                uint8_t b = syms[t];
                auto [rl, rr] = lvl.index.rank_pair(b, L[i], R[i] + 1);
                cl[t * k + i] = lvl.C[b] + rl;
                cr[t * k + i] = lvl.C[b] + rr - 1;
            }
        }
    }

    for (int t = 0; t < m; ++t) {
        intersect_wavelet_naive_rec(wm, d + 1, k, cl + t * k, cr + t * k,
                                    (prefix << 8) | syms[t], ws, cb);
    }
}

template <class WmT, class Callback>
static void intersect_wavelet_naive(const WmT& wm,
                                    const std::vector<std::pair<uint64_t, uint64_t>>& raw_intervals,
                                    NaiveWorkspace& ws, Callback&& cb) {
    const size_t k = raw_intervals.size();
    if (k == 0) return;
    auto sorted = raw_intervals;
    for (const auto& [l, r] : sorted) {
        if (l > r) return;
    }
    std::sort(sorted.begin(), sorted.end(), [](const auto& a, const auto& b) {
        return (a.second - a.first) < (b.second - b.first);
    });
    ws.ensure(k);
    uint64_t L[64], R[64];
    for (size_t i = 0; i < k; ++i) {
        L[i] = sorted[i].first;
        R[i] = sorted[i].second;
    }
    intersect_wavelet_naive_rec(wm, 0, k, L, R, 0, ws, cb);
}

struct BenchCase {
    std::string name;
    std::vector<std::pair<uint64_t, uint64_t>> intervals;
};

static std::string fmt_size(uint64_t n) {
    char buf[32];
    if (n >= 1000000) std::snprintf(buf, sizeof(buf), "%.1fM", n / 1e6);
    else if (n >= 1000) std::snprintf(buf, sizeof(buf), "%.1fK", n / 1e3);
    else std::snprintf(buf, sizeof(buf), "%lu", static_cast<unsigned long>(n));
    return buf;
}

template <class BwtT>
static std::vector<BenchCase> build_workload(const BwtT& bwt) {
    const auto& wm = bwt.get_wm();
    const uint64_t n = wm.size();

    std::vector<std::pair<uint64_t, uint64_t>> all_ivs;
    uint64_t p = 1;
    while (true) {
        uint64_t l = bwt.get_C(p);
        if (l >= n) break;
        uint64_t r_excl = bwt.get_C(p + 1);
        if (r_excl > l && r_excl <= n + 1) {
            all_ivs.emplace_back(l, r_excl - 1);
        }
        ++p;
    }

    std::sort(all_ivs.begin(), all_ivs.end(), [](const auto& a, const auto& b) {
        return (a.second - a.first) < (b.second - b.first);
    });

    std::cout << "Discovered " << all_ivs.size() << " non-empty predicate intervals in m_bwt_s.\n";
    if (!all_ivs.empty()) {
        std::cout << "  Smallest: " << (all_ivs.front().second - all_ivs.front().first + 1)
                  << ", Median: " << (all_ivs[all_ivs.size() / 2].second - all_ivs[all_ivs.size() / 2].first + 1)
                  << ", Largest: " << (all_ivs.back().second - all_ivs.back().first + 1) << "\n";
    }

    auto pick_by_size = [&](uint64_t min_sz, uint64_t max_sz, size_t count, size_t offset = 0) {
        std::vector<std::pair<uint64_t, uint64_t>> res;
        size_t skipped = 0;
        for (const auto& iv : all_ivs) {
            uint64_t sz = iv.second - iv.first + 1;
            if (sz >= min_sz && sz <= max_sz) {
                if (skipped < offset) { ++skipped; continue; }
                res.push_back(iv);
                if (res.size() == count) break;
            }
        }
        return res;
    };

    auto pick_top = [&](size_t count, size_t skip_top = 0) {
        std::vector<std::pair<uint64_t, uint64_t>> res;
        for (size_t i = 0; i < count && (skip_top + i) < all_ivs.size(); ++i) {
            res.push_back(all_ivs[all_ivs.size() - 1 - skip_top - i]);
        }
        return res;
    };

    std::vector<BenchCase> cases;
    auto add_case = [&](const std::string& label, std::vector<std::pair<uint64_t, uint64_t>> ivs) {
        if (ivs.size() < 2) return;
        std::string desc = label + " [";
        for (size_t i = 0; i < ivs.size(); ++i) {
            if (i > 0) desc += " x ";
            desc += fmt_size(ivs[i].second - ivs[i].first + 1);
        }
        desc += "]";
        cases.push_back({desc, std::move(ivs)});
    };

    if (n > 10000000) {
        add_case("2-way Small x Small", pick_by_size(500, 2000, 2, 10));
        add_case("2-way Med x Med (A)", pick_by_size(10000, 50000, 2, 5));
        add_case("2-way Med x Med (B)", pick_by_size(50000, 200000, 2, 2));
        add_case("2-way Large x Large (A)", pick_by_size(500000, 2000000, 2, 0));
        add_case("2-way Large x Large (B)", pick_by_size(2000000, 10000000, 2, 0));
        add_case("2-way Huge x Huge (top)", pick_top(2, 1));
        {
            auto sm = pick_by_size(200, 1000, 1, 20);
            auto lg = pick_top(1, 1);
            if (!sm.empty() && !lg.empty()) add_case("2-way Skewed Tiny x Huge", {sm[0], lg[0]});
        }
        {
            auto sm = pick_by_size(5000, 15000, 1, 10);
            auto lg = pick_top(1, 2);
            if (!sm.empty() && !lg.empty()) add_case("2-way Skewed Small x Huge", {sm[0], lg[0]});
        }
        {
            auto md = pick_by_size(100000, 300000, 1, 5);
            auto lg = pick_top(1, 1);
            if (!md.empty() && !lg.empty()) add_case("2-way Skewed Med x Huge", {md[0], lg[0]});
        }
        add_case("3-way Med x3", pick_by_size(20000, 100000, 3, 5));
        add_case("3-way Large x3", pick_by_size(1000000, 5000000, 3, 0));
        add_case("3-way Huge x3 (top)", pick_top(3, 1));
        {
            auto sm = pick_by_size(1000, 3000, 1, 15);
            auto lg = pick_top(2, 1);
            if (!sm.empty() && lg.size() == 2) add_case("3-way Skewed Small x Huge x2", {sm[0], lg[0], lg[1]});
        }
        add_case("4-way Med x4", pick_by_size(50000, 200000, 4, 0));
        add_case("4-way Large x4", pick_by_size(1000000, 10000000, 4, 0));
        add_case("4-way Huge x4 (top)", pick_top(4, 1));
        {
            auto sm = pick_by_size(2000, 5000, 1, 5);
            auto md = pick_by_size(100000, 300000, 1, 5);
            auto lg = pick_top(2, 1);
            if (!sm.empty() && !md.empty() && lg.size() == 2)
                add_case("4-way Skewed SxMxHxH", {sm[0], md[0], lg[0], lg[1]});
        }
        add_case("8-way Large x8", pick_by_size(500000, 10000000, 8, 0));
        add_case("8-way Huge x8 (top)", pick_top(8, 1));
        {
            auto sm = pick_by_size(5000, 20000, 2, 0);
            auto lg = pick_top(6, 1);
            if (sm.size() == 2 && lg.size() == 6) {
                std::vector<std::pair<uint64_t, uint64_t>> v = {sm[0], sm[1]};
                v.insert(v.end(), lg.begin(), lg.end());
                add_case("8-way Skewed 2S+6H", std::move(v));
            }
        }
    } else {
        add_case("2-way Med", pick_by_size(500, 5000, 2, 0));
        add_case("2-way Top", pick_top(2, 0));
        add_case("3-way Top", pick_top(3, 0));
        add_case("4-way Top", pick_top(4, 0));
        add_case("8-way Top", pick_top(8, 0));
    }
    return cases;
}

template <class Fn>
static double bench_median_us(Fn&& fn, int repeats, uint64_t& out_count, uint64_t& out_hash) {
    std::vector<double> times;
    times.reserve(repeats);
    for (int r = 0; r < repeats; ++r) {
        uint64_t cnt = 0, h = 0;
        auto t0 = std::chrono::steady_clock::now();
        fn([&](uint64_t v) {
            ++cnt;
            h = (h * 1315423911ULL) ^ v;
            return true;
        });
        auto t1 = std::chrono::steady_clock::now();
        times.push_back(std::chrono::duration<double, std::micro>(t1 - t0).count());
        out_count = cnt;
        out_hash = h;
    }
    std::sort(times.begin(), times.end());
    return times[times.size() / 2];
}

template <class BwtT>
static int run_suite(const std::string& path, int repeats, int multi_threshold) {
    std::cout << "Loading ONLY m_bwt_s from: " << path << "\n";
    std::cout << "RSS before load: " << std::fixed << std::setprecision(3) << current_rss_gib() << " GiB\n";

    BwtT bwt_s;
    {
        auto t0 = std::chrono::steady_clock::now();
        std::ifstream in(path, std::ios::binary);
        if (!in) {
            std::cerr << "ERROR: cannot open " << path << "\n";
            return 1;
        }
        bwt_s.load(in);
        auto t1 = std::chrono::steady_clock::now();
        double sec = std::chrono::duration<double>(t1 - t0).count();
        std::cout << "Loaded m_bwt_s in " << std::setprecision(2) << sec << " s. "
                  << "n=" << bwt_s.get_wm().size()
                  << ", k_byte=" << bwt_s.get_wm().k_byte
                  << ", max_val=" << bwt_s.get_wm().max_val << "\n";
    }
    std::cout << "RSS after load:  " << std::setprecision(3) << current_rss_gib() << " GiB\n\n";

    auto cases = build_workload(bwt_s);
    std::cout << "\nRunning " << cases.size() << " intersection benchmarks (repeats=" << repeats
              << ", multi_threshold=" << multi_threshold << ")...\n\n";

    NaiveWorkspace naive_ws;
    cgd::ring::wavelet_intersect_workspace simd_ws;
    simd_ws.multi_threshold = multi_threshold;

    std::cout << std::left << std::setw(54) << "Workload"
              << std::right << std::setw(10) << "|Result|"
              << std::setw(12) << "Leap(us)"
              << std::setw(12) << "Naive(us)"
              << std::setw(12) << "SIMD(us)"
              << std::setw(11) << "SIMD/Leap"
              << std::setw(11) << "SIMD/Naive"
              << "\n";
    std::cout << std::string(122, '-') << std::endl;

    double log_sum_vs_leap = 0.0, log_sum_vs_naive = 0.0;
    int valid_cases = 0;

    for (const auto& bc : cases) {
        uint64_t L[64], R[64];
        const size_t k = bc.intervals.size();
        for (size_t i = 0; i < k; ++i) {
            L[i] = bc.intervals[i].first;
            R[i] = bc.intervals[i].second;
        }

        auto verify_run = [](auto&& fn) {
            uint64_t cnt = 0, h1 = 14695981039346656037ULL, h2 = 0x9e3779b97f4a7c15ULL, prev = 0;
            bool sorted_ok = true;
            fn([&](uint64_t v) {
                if (cnt > 0 && v <= prev) sorted_ok = false;
                prev = v;
                ++cnt;
                h1 = (h1 ^ v) * 1099511628211ULL;
                h2 = (h2 * 6364136223846793005ULL + 1442695040888963407ULL) ^ (v + 0x9e3779b97f4a7c15ULL);
                return true;
            });
            return std::tuple<uint64_t, uint64_t, uint64_t, bool>{cnt, h1, h2, sorted_ok};
        };

        auto [vc1, vh1a, vh1b, ok1] = verify_run([&](auto&& cb) { intersect_leap_cached(bwt_s, bc.intervals, cb); });
        auto [vc2, vh2a, vh2b, ok2] = verify_run([&](auto&& cb) { intersect_wavelet_naive(bwt_s.get_wm(), bc.intervals, naive_ws, cb); });
        auto [vc3, vh3a, vh3b, ok3] = verify_run([&](auto&& cb) {
            cgd::ring::for_each_wavelet_intersect(bwt_s.get_wm(), L, R, k, simd_ws, cb);
        });

        if (!ok1 || !ok2 || !ok3 || vc1 != vc2 || vc1 != vc3 || vh1a != vh2a || vh1a != vh3a || vh1b != vh2b || vh1b != vh3b) {
            std::cerr << "MISMATCH on " << bc.name << "\n";
            return 2;
        }

        int eff_repeats = repeats;
        if (vc1 > 500000) eff_repeats = std::min(repeats, 1);
        else if (vc1 > 50000) eff_repeats = std::min(repeats, 3);

        uint64_t c1 = 0, h1 = 0, c2 = 0, h2 = 0, c3 = 0, h3 = 0;
        double t_leap = bench_median_us([&](auto&& cb) { intersect_leap_cached(bwt_s, bc.intervals, cb); }, eff_repeats, c1, h1);
        double t_naive = bench_median_us([&](auto&& cb) { intersect_wavelet_naive(bwt_s.get_wm(), bc.intervals, naive_ws, cb); }, eff_repeats, c2, h2);
        double t_simd = bench_median_us([&](auto&& cb) {
            cgd::ring::for_each_wavelet_intersect(bwt_s.get_wm(), L, R, k, simd_ws, cb);
        }, eff_repeats, c3, h3);

        double sp_leap = t_leap / t_simd;
        double sp_naive = t_naive / t_simd;
        log_sum_vs_leap += std::log(sp_leap);
        log_sum_vs_naive += std::log(sp_naive);
        ++valid_cases;

        std::cout << std::left << std::setw(54) << bc.name
                  << std::right << std::setw(10) << c1
                  << std::setw(12) << std::fixed << std::setprecision(1) << t_leap
                  << std::setw(12) << t_naive
                  << std::setw(12) << t_simd
                  << std::setw(10) << std::setprecision(2) << sp_leap << "x"
                  << std::setw(10) << sp_naive << "x"
                  << std::endl;
    }

    if (valid_cases > 0) {
        std::cout << std::string(122, '-') << "\n";
        std::cout << "Geometric mean speedup (SIMD vs Cached Leap):   "
                  << std::fixed << std::setprecision(2) << std::exp(log_sum_vs_leap / valid_cases) << "x\n";
        std::cout << "Geometric mean speedup (SIMD vs Naive Wavelet): "
                  << std::fixed << std::setprecision(2) << std::exp(log_sum_vs_naive / valid_cases) << "x\n";
    }
    std::cout << "Peak/Final RSS: " << std::setprecision(3) << current_rss_gib() << " GiB\n";
    return 0;
}

int main(int argc, char** argv) {
    std::string path = "/home/arias/msc/test/wdbench.dat.b-ring";
    int repeats = 3;
    int multi_threshold = 0;
    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "--repeats" && i + 1 < argc) repeats = std::stoi(argv[++i]);
        else if (arg == "--threshold" && i + 1 < argc) multi_threshold = std::stoi(argv[++i]);
        else path = arg;
    }

    if (path.size() >= 8 && path.substr(path.size() - 8) == ".cb-ring") {
        return run_suite<cgd::ring::compressed_byte_bwt>(path, repeats, multi_threshold);
    }
    return run_suite<cgd::ring::byte_bwt<>>(path, repeats, multi_threshold);
}
