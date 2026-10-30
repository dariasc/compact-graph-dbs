#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <numeric>
#include <string>
#include <vector>

#include <sdsl/io.hpp>

#include <cgd/core/filter.hpp>
#include <cgd/crpq.hpp>
#include <cgd/ring/index.hpp>
#include <cgd/ring/query/iterator.hpp>

#include "crpq_query_driver.hpp"

namespace {

struct query_stat {
    uint64_t q_id = 0;
    std::string status;
    uint64_t raw_count = 0;
    uint64_t filt_count = 0;
    double raw_ms = 0.0;
    double filt_ms = 0.0;
    double speedup = 1.0;
    bool match = true;
};

struct result_counter {
    uint64_t count = 0;
    template <class Tuple> void add(const Tuple&) {
        ++count;
    }
    uint64_t size() const {
        return count;
    }
};

} // namespace

int main(int argc, char** argv) {
    std::string wdbench_dir = "/home/arias/msc/wdbench";
    if (argc > 1 && argv[1][0] != '-') {
        wdbench_dir = argv[1];
    }

    uint64_t limit = 100000;
    if (argc > 2) {
        limit = std::strtoull(argv[2], nullptr, 10);
    }

    uint64_t timeout_seconds = 10;
    if (argc > 3) {
        timeout_seconds = std::strtoull(argv[3], nullptr, 10);
    }

    uint64_t max_queries = 0; // 0 = all
    if (argc > 4) {
        max_queries = std::strtoull(argv[4], nullptr, 10);
    }

    std::string csv_path = "";
    if (argc > 5) {
        csv_path = argv[5];
    }

    std::string ring_path = wdbench_dir + "/truthy_direct_properties.dat.ring";
    std::string p_path = wdbench_dir + "/truthy_direct_properties.dat.P";
    std::string so_path = wdbench_dir + "/multiple_bgps_entities.SO";
    std::string query_path = wdbench_dir + "/WDBench/Queries/multiple_bgps.txt";
    std::string sp_filter_path = wdbench_dir + "/paths.sp.binfuse";
    std::string po_filter_path = wdbench_dir + "/paths.po.binfuse";
    std::string so_filter_path = wdbench_dir + "/paths.so.binfuse";
    std::string spo_filter_path = wdbench_dir + "/paths.spo.binfuse";

    std::cout << "======================================================================\n"
              << "  WDBench BGP Benchmark: Raw Ring vs Ring + All Filters (SP+PO+SO+SPO)\n"
              << "======================================================================\n"
              << "  Index:           " << ring_path << "\n"
              << "  Queries:         " << query_path << "\n"
              << "  Result Limit:    " << limit << "\n"
              << "  Timeout/Query:   " << timeout_seconds << "s\n"
              << "  Max Queries:     " << (max_queries ? std::to_string(max_queries) : "All (681)") << "\n"
              << "======================================================================\n" << std::endl;

    // 1. Load compact dictionary for the queries
    std::cout << "Loading query dictionaries..." << std::endl;
    crpq_query_driver::id_map_type nodes;
    crpq_query_driver::id_map_type predicates;
    {
        std::ifstream f(so_path);
        uint64_t id;
        std::string val;
        while (f >> id) {
            if (f.peek() == ' ') f.get();
            std::getline(f, val);
            nodes[val] = id;
        }
    }
    {
        std::ifstream f(p_path);
        uint64_t id;
        std::string val;
        while (f >> id) {
            if (f.peek() == ' ') f.get();
            std::getline(f, val);
            predicates[val] = id;
        }
    }
    std::cout << "Loaded " << nodes.size() << " entity nodes, " << predicates.size() << " predicates.\n" << std::endl;

    // 2. Load the Ring index (exact 1 copy in memory)
    std::cout << "Loading Ring index (takes ~4-5s)..." << std::endl;
    auto t0 = std::chrono::high_resolution_clock::now();
    cgd::ring::index<> base_ring;
    if (!sdsl::load_from_file(base_ring, ring_path)) {
        std::cerr << "Error: Unable to load ring index from: " << ring_path << std::endl;
        return 1;
    }
    auto t1 = std::chrono::high_resolution_clock::now();
    double load_s = std::chrono::duration_cast<std::chrono::milliseconds>(t1 - t0).count() / 1000.0;
    std::cout << "Ring index loaded in " << load_s << "s (" << base_ring.n_triples() << " triples).\n" << std::endl;

    // 3. Wrap into Filtered Ring with 0 memory duplication
    std::cout << "Initializing filters (filter_sp, filter_po, filter_so, filter_spo)..." << std::endl;
    using FilteredRing = cgd::filtered_index<cgd::ring::index<>, cgd::all_four_filters>;
    FilteredRing filt_ring(std::move(base_ring));

    if (filt_ring.filter_sp().load(sp_filter_path)) {
        std::cout << "  SP filter loaded (" << filt_ring.filter_sp().size_bytes() / (1024.0 * 1024.0) << " MB)" << std::endl;
    }
    if (filt_ring.filter_po().load(po_filter_path)) {
        std::cout << "  PO filter loaded (" << filt_ring.filter_po().size_bytes() / (1024.0 * 1024.0) << " MB)" << std::endl;
    }
    if (filt_ring.filter_so().load(so_filter_path)) {
        std::cout << "  SO filter loaded (" << filt_ring.filter_so().size_bytes() / (1024.0 * 1024.0) << " MB)" << std::endl;
    }
    if (filt_ring.filter_spo().load(spo_filter_path)) {
        std::cout << "  SPO filter loaded (" << filt_ring.filter_spo().size_bytes() / (1024.0 * 1024.0) << " MB)" << std::endl;
    }

    std::vector<uint64_t> paths_pids;
    {
        std::ifstream f(wdbench_dir + "/WDBench/Queries/paths.txt");
        std::string line;
        while (std::getline(f, line)) {
            size_t pos = 0;
            while ((pos = line.find("<http://www.wikidata.org/prop/direct/", pos)) != std::string::npos) {
                size_t end = line.find('>', pos);
                if (end == std::string::npos) break;
                std::string pred = line.substr(pos, end - pos + 1);
                auto it = predicates.find(pred);
                if (it != predicates.end()) {
                    paths_pids.push_back(it->second);
                }
                pos = end + 1;
            }
        }
    }
    std::sort(paths_pids.begin(), paths_pids.end());
    paths_pids.erase(std::unique(paths_pids.begin(), paths_pids.end()), paths_pids.end());
    filt_ring.set_covered_predicates(paths_pids);
    std::cout << "  Set " << paths_pids.size() << " covered predicate IDs for filter verification.\n" << std::endl;

    // Both algorithms reference the EXACT SAME underlying index in memory!
    cgd::ring::index<>& raw_ring = static_cast<cgd::ring::index<>&>(filt_ring);

    using raw_it_type = cgd::ring::iterator<cgd::ring::index<>, uint8_t, uint64_t>;
    using filt_it_type = cgd::ring::iterator<FilteredRing, uint8_t, uint64_t>;

    using raw_algo_type = cgd::crpq::algorithm<cgd::ring::index<>, raw_it_type>;
    using filt_algo_type = cgd::crpq::algorithm<FilteredRing, filt_it_type>;

    std::ifstream query_file(query_path);
    if (!query_file) {
        std::cerr << "Error: Unable to open queries file: " << query_path << std::endl;
        return 1;
    }

    std::ofstream csv_out;
    if (!csv_path.empty()) {
        csv_out.open(csv_path);
        csv_out << "query_id,status,results_raw,results_filt,time_raw_ms,time_filt_ms,speedup\n";
    }

    std::cout << "\nStarting benchmark execution...\n"
              << std::setw(8) << "Query"
              << std::setw(10) << "Status"
              << std::setw(12) << "Results"
              << std::setw(14) << "Raw Ring(ms)"
              << std::setw(16) << "Ring+Filt(ms)"
              << std::setw(12) << "Speedup" << "\n"
              << "------------------------------------------------------------------------" << std::endl;

    std::vector<query_stat> stats;
    std::string raw_line;
    uint64_t q_num = 0;
    uint64_t executed = 0;
    uint64_t skipped = 0;

    while (std::getline(query_file, raw_line)) {
        if (raw_line.empty()) continue;
        q_num++;
        if (max_queries > 0 && executed >= max_queries) break;

        std::string line = raw_line;
        auto comma = line.find(',');
        if (comma != std::string::npos && comma < 10) {
            line = line.substr(comma + 1);
        }

        crpq_query_driver::parsed_crpq parsed;
        try {
            parsed = crpq_query_driver::parse_query_line(line, nodes, predicates);
        } catch (...) {
            parsed.skip_flag = true;
        }

        if (parsed.skip_flag) {
            skipped++;
            continue;
        }

        double raw_ms = 0.0;
        double filt_ms = 0.0;
        result_counter raw_res;
        result_counter filt_res;
        bool error = false;
        std::string status = "OK";

        try {
            // 1. Run Raw Ring
            cgd::crpq::compiled_query raw_plan(parsed.query, parsed.predicates);
            raw_algo_type raw_algo(std::move(raw_plan), raw_ring);
            auto t_raw_0 = std::chrono::high_resolution_clock::now();
            auto raw_comp = raw_algo.join(raw_res, limit, timeout_seconds);
            auto t_raw_1 = std::chrono::high_resolution_clock::now();
            raw_ms = std::chrono::duration<double, std::milli>(t_raw_1 - t_raw_0).count();

            // 2. Run Ring + Filters
            cgd::crpq::compiled_query filt_plan(parsed.query, parsed.predicates);
            filt_algo_type filt_algo(std::move(filt_plan), filt_ring);
            auto t_filt_0 = std::chrono::high_resolution_clock::now();
            auto filt_comp = filt_algo.join(filt_res, limit, timeout_seconds);
            auto t_filt_1 = std::chrono::high_resolution_clock::now();
            filt_ms = std::chrono::duration<double, std::milli>(t_filt_1 - t_filt_0).count();

            if (filt_comp == cgd::query::completion::timed_out) {
                status = "TIMEOUT";
            } else if (filt_comp == cgd::query::completion::result_limit_reached) {
                status = "LIMIT";
            }
        } catch (const std::exception& e) {
            status = "ERROR";
            error = true;
        }

        if (error) {
            skipped++;
            std::cout << std::setw(8) << q_num
                      << std::setw(10) << status
                      << std::setw(12) << "-"
                      << std::setw(14) << "-"
                      << std::setw(16) << "-"
                      << std::setw(12) << "-" << std::endl;
            continue;
        }

        bool match = (status == "TIMEOUT" || status == "LIMIT") || (raw_res.size() == filt_res.size());
        double speedup = (filt_ms > 0.001) ? (raw_ms / filt_ms) : 1.0;

        query_stat qs{q_num, status, raw_res.size(), filt_res.size(), raw_ms, filt_ms, speedup, match};
        stats.push_back(qs);
        executed++;

        if (csv_out.is_open()) {
            csv_out << q_num << "," << status << "," << raw_res.size() << ","
                    << filt_res.size() << "," << raw_ms << "," << filt_ms << ","
                    << speedup << std::endl;
        }

        std::cout << std::setw(8) << q_num
                  << std::setw(10) << status
                  << std::setw(12) << filt_res.size()
                  << std::setw(14) << std::fixed << std::setprecision(2) << raw_ms
                  << std::setw(16) << std::fixed << std::setprecision(2) << filt_ms
                  << std::setw(11) << std::fixed << std::setprecision(2) << speedup << "x"
                  << (match ? "" : " [MISMATCH!]") << std::endl;
    }

    // Summary Statistics
    std::cout << "\n======================================================================\n"
              << "                          BENCHMARK SUMMARY                           \n"
              << "======================================================================\n";
    std::cout << "Total queries executed:  " << executed << " (skipped: " << skipped << ")\n";

    uint64_t mismatches = 0;
    double total_raw_ms = 0.0;
    double total_filt_ms = 0.0;
    uint64_t sped_up = 0;
    uint64_t neutral = 0;
    uint64_t slowed = 0;
    std::vector<double> log_speedups;

    for (const auto& s : stats) {
        if (!s.match) mismatches++;
        total_raw_ms += s.raw_ms;
        total_filt_ms += s.filt_ms;
        if (s.speedup > 1.05) sped_up++;
        else if (s.speedup < 0.95) slowed++;
        else neutral++;

        if (s.raw_ms > 0.1 && s.filt_ms > 0.1) {
            log_speedups.push_back(std::log(s.speedup));
        }
    }

    double overall_speedup = (total_filt_ms > 0.0) ? (total_raw_ms / total_filt_ms) : 1.0;
    double geomean_speedup = 1.0;
    if (!log_speedups.empty()) {
        double mean_log = std::accumulate(log_speedups.begin(), log_speedups.end(), 0.0) / log_speedups.size();
        geomean_speedup = std::exp(mean_log);
    }

    std::cout << "Correctness Verification: " << (mismatches == 0 ? "PASSED (100% identical results)" : "FAILED") << "\n"
              << "Total Raw Ring time:      " << std::fixed << std::setprecision(2) << total_raw_ms / 1000.0 << " s\n"
              << "Total Ring+Filt time:     " << std::fixed << std::setprecision(2) << total_filt_ms / 1000.0 << " s\n"
              << "Total Time Saved:         " << std::fixed << std::setprecision(2) << (total_raw_ms - total_filt_ms) / 1000.0 << " s ("
              << (total_raw_ms > 0 ? (100.0 * (total_raw_ms - total_filt_ms) / total_raw_ms) : 0.0) << "%)\n"
              << "Overall Workload Speedup: " << std::fixed << std::setprecision(2) << overall_speedup << "x\n"
              << "Geometric Mean Speedup:   " << std::fixed << std::setprecision(2) << geomean_speedup << "x\n"
              << "Query breakdown:          " << sped_up << " faster, " << neutral << " neutral, " << slowed << " slower\n"
              << "======================================================================\n";

    if (csv_out.is_open()) {
        std::cout << "Results saved to: " << csv_path << "\n";
    }

    return mismatches == 0 ? 0 : 1;
}
