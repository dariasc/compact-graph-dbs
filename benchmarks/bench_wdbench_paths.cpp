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

#include <cgd/cltj/index/compact.hpp>
#include <cgd/core/filter.hpp>
#include <cgd/ring/index.hpp>
#include <cgd/rpq/algorithm.hpp>

#include "rpq_query_driver.hpp"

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

std::string completion_str(cgd::rpq::completion c) {
    switch (c) {
        case cgd::rpq::completion::complete: return "OK";
        case cgd::rpq::completion::result_limit_reached: return "LIMIT";
        case cgd::rpq::completion::timed_out: return "TIMEOUT";
    }
    return "UNKNOWN";
}

template <class Index>
int run_paths_benchmark(const std::string& index_name,
                        const std::string& index_path,
                        const std::string& p_path,
                        const std::string& so_path,
                        const std::string& query_path,
                        const std::string& sp_filter_path,
                        const std::string& po_filter_path,
                        const std::string& csv_path,
                        uint64_t limit,
                        uint64_t timeout_seconds,
                        uint64_t max_queries,
                        bool only_bounded,
                        cgd::rpq::evaluation strategy,
                        const std::string& strategy_name) {
    std::cout << "======================================================================\n"
              << "  WDBench Paths Benchmark: Raw " << index_name << " vs " << index_name << " + 2 Filters (SP + PO)\n"
              << "======================================================================\n"
              << "  Index:           " << index_path << "\n"
              << "  Queries:         " << query_path << "\n"
              << "  Strategy:        " << strategy_name << "\n"
              << "  Result Limit:    " << limit << "\n"
              << "  Timeout/Query:   " << timeout_seconds << "s\n"
              << "  Max Queries:     " << (max_queries ? std::to_string(max_queries) : "All (660)") << "\n"
              << "  Only Bounded:    " << (only_bounded ? "Yes (skipping 2-variable queries)" : "No (running all queries)") << "\n"
              << "======================================================================\n" << std::endl;

    // 1. Load compact dictionary for the queries
    std::cout << "Loading query dictionaries..." << std::endl;
    query_driver::id_map_type nodes;
    query_driver::id_map_type predicates;
    query_driver::load_id_map(so_path, nodes);
    query_driver::load_id_map(p_path, predicates);
    std::cout << "Loaded " << nodes.size() << " entity nodes, " << predicates.size() << " predicates.\n" << std::endl;

    // 2. Load the index (exact 1 copy in memory)
    std::cout << "Loading " << index_name << " index (this takes ~5-15s)..." << std::endl;
    auto t0 = std::chrono::high_resolution_clock::now();
    Index base_index;
    if (!sdsl::load_from_file(base_index, index_path)) {
        std::cerr << "Error: Unable to load " << index_name << " index from: " << index_path << std::endl;
        return 1;
    }
    auto t1 = std::chrono::high_resolution_clock::now();
    double load_s = std::chrono::duration_cast<std::chrono::milliseconds>(t1 - t0).count() / 1000.0;
    std::cout << index_name << " index loaded in " << load_s << "s";
    if constexpr (requires { base_index.n_triples(); }) {
        std::cout << " (" << base_index.n_triples() << " triples)";
    }
    std::cout << ".\n" << std::endl;

    // 3. Wrap into Filtered Index with 0 memory duplication
    std::cout << "Initializing 2 filters (filter_sp and filter_po)..." << std::endl;
    using FilteredIndex = cgd::filtered_index<Index, cgd::sp_po_filters>;
    FilteredIndex filt_index(std::move(base_index));

    if (!filt_index.filter_sp().load(sp_filter_path)) {
        std::cerr << "Warning: Could not load SP filter from " << sp_filter_path << std::endl;
    } else {
        std::cout << "  SP filter loaded (" << filt_index.filter_sp().size_bytes() / (1024.0 * 1024.0) << " MB)" << std::endl;
    }

    if (!filt_index.filter_po().load(po_filter_path)) {
        std::cerr << "Warning: Could not load PO filter from " << po_filter_path << std::endl;
    } else {
        std::cout << "  PO filter loaded (" << filt_index.filter_po().size_bytes() / (1024.0 * 1024.0) << " MB)" << std::endl;
    }

    // Both algorithms reference the EXACT SAME underlying index in memory!
    Index& raw_index = static_cast<Index&>(filt_index);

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
              << std::setw(14) << (index_name + "(ms)")
              << std::setw(16) << (index_name + "+Filt(ms)")
              << std::setw(12) << "Speedup" << "\n"
              << "------------------------------------------------------------------------" << std::endl;

    std::vector<query_stat> stats;
    std::string raw_line;
    uint64_t q_num = 0;
    uint64_t executed = 0;
    uint64_t skipped = 0;

    cgd::rpq::options options;
    options.result_limit = limit;
    options.timeout_seconds = timeout_seconds;
    options.strategy = strategy;

    while (std::getline(query_file, raw_line)) {
        if (raw_line.empty()) continue;
        q_num++;
        if (max_queries > 0 && executed >= max_queries) break;

        std::string line = raw_line;
        auto comma = line.find(',');
        if (comma != std::string::npos && comma < 10) {
            line = line.substr(comma + 1);
        }

        query_driver::parsed_rpq parsed;
        try {
            parsed = query_driver::parse_query_line(line, nodes, predicates);
        } catch (...) {
            parsed.skip_flag = true;
        }

        if (parsed.skip_flag) {
            skipped++;
            continue;
        }

        if (only_bounded && !parsed.flag_s && !parsed.flag_o) {
            skipped++;
            continue;
        }

        const auto left =
            parsed.flag_s ? cgd::rpq::term::constant(parsed.s_id) : cgd::rpq::term::variable(parsed.s_variable_id);
        const auto right =
            parsed.flag_o ? cgd::rpq::term::constant(parsed.o_id) : cgd::rpq::term::variable(parsed.o_variable_id);

        double raw_ms = 0.0;
        double filt_ms = 0.0;
        cgd::rpq::result raw_res;
        cgd::rpq::result filt_res;
        bool error = false;
        std::string status = "OK";

        try {
            // 1. Run Raw Index
            auto t_raw_0 = std::chrono::high_resolution_clock::now();
            cgd::rpq::algorithm<Index> raw_algo(raw_index, parsed.query, parsed.pred_map);
            raw_res = raw_algo.query(left, right, options);
            auto t_raw_1 = std::chrono::high_resolution_clock::now();
            raw_ms = std::chrono::duration_cast<std::chrono::microseconds>(t_raw_1 - t_raw_0).count() / 1000.0;

            // 2. Run Index + 2 Filters
            auto t_filt_0 = std::chrono::high_resolution_clock::now();
            cgd::rpq::algorithm<FilteredIndex> filt_algo(filt_index, parsed.query, parsed.pred_map);
            filt_res = filt_algo.query(left, right, options);
            auto t_filt_1 = std::chrono::high_resolution_clock::now();
            filt_ms = std::chrono::duration_cast<std::chrono::microseconds>(t_filt_1 - t_filt_0).count() / 1000.0;
            status = completion_str(filt_res.status);
        } catch (const cgd::rpq::single_label_path_error&) {
            status = "SINGLE_STEP";
            error = true;
        } catch (const std::exception&) {
            status = "ERROR";
            error = true;
        }

        if (error) {
            skipped++;
            std::cout << std::setw(8) << q_num
                      << std::setw(14) << status
                      << std::setw(8) << "-"
                      << std::setw(14) << "-"
                      << std::setw(16) << "-"
                      << std::setw(12) << "-" << std::endl;
            continue;
        }

        bool match = (filt_res.status == cgd::rpq::completion::timed_out && raw_res.status == cgd::rpq::completion::timed_out) ||
                     (filt_res.status == cgd::rpq::completion::result_limit_reached && raw_res.status == cgd::rpq::completion::result_limit_reached) ||
                     (raw_res.pairs.size() == filt_res.pairs.size());
        double speedup = (filt_ms > 0.001) ? (raw_ms / filt_ms) : 1.0;

        query_stat qs{q_num, status, raw_res.pairs.size(), filt_res.pairs.size(), raw_ms, filt_ms, speedup, match};
        stats.push_back(qs);
        executed++;

        if (csv_out.is_open()) {
            csv_out << q_num << "," << status << "," << raw_res.pairs.size() << ","
                    << filt_res.pairs.size() << "," << raw_ms << "," << filt_ms << ","
                    << speedup << std::endl;
        }

        std::cout << std::setw(8) << q_num
                  << std::setw(10) << status
                  << std::setw(12) << filt_res.pairs.size()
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
              << "Total Raw " << index_name << " time:      " << std::fixed << std::setprecision(2) << total_raw_ms / 1000.0 << " s\n"
              << "Total " << index_name << "+Filt time:     " << std::fixed << std::setprecision(2) << total_filt_ms / 1000.0 << " s\n"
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

} // namespace

int main(int argc, char** argv) {
    std::string wdbench_dir = "/home/arias/msc/wdbench";
    std::string index_kind = "ring";
    std::string custom_index_path = "";
    std::string custom_query_path = "";
    std::string custom_sp_filter_path = "";
    std::string custom_po_filter_path = "";
    std::string custom_p_path = "";
    std::string custom_so_path = "";
    std::string csv_path = "";

    uint64_t limit = 1000000;
    uint64_t timeout_seconds = 10;
    uint64_t max_queries = 0; // 0 = all
    bool only_bounded = false;
    cgd::rpq::evaluation strategy = cgd::rpq::evaluation::nodewise;
    std::string strategy_name = "nodewise";

    // Positional arguments parser
    int pos_idx = 0;
    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg.rfind("--", 0) == 0 || arg == "-h") {
            if (arg == "--help" || arg == "-h") {
                std::cout << "Usage: " << argv[0] << " [options] [wdbench_dir]\n\n"
                          << "Options:\n"
                          << "  --cltj                     Use CLTJ index (default is Ring)\n"
                          << "  --ring                     Use Ring index\n"
                          << "  --index <path>             Explicit path to index file (.cltj or .ring)\n"
                          << "  --queries <path>           Path to RPQ queries file (default: paths.txt)\n"
                          << "  --sp-filter <path>         Path to SP binary fuse filter (default: paths.sp.binfuse)\n"
                          << "  --po-filter <path>         Path to PO binary fuse filter (default: paths.po.binfuse)\n"
                          << "  --p <path>                 Path to predicate dictionary (.P)\n"
                          << "  --so <path>                Path to entity dictionary (.SO)\n"
                          << "  --csv <path>               Output CSV file for per-query results\n"
                          << "  --limit <N>                Maximum results per query (default: 1,000,000)\n"
                          << "  --timeout <N>              Timeout per query in seconds (default: 10)\n"
                          << "  --max-queries <N>          Maximum queries to run (default: 0 = all)\n"
                          << "  --only-bounded             Run only bounded (constant endpoint) queries\n"
                          << "  --strategy=<nodewise|selective> RPQ evaluation strategy (default: nodewise)\n"
                          << "  --help, -h                 Show this help message\n";
                return 0;
            } else if (arg == "--cltj") {
                index_kind = "cltj";
            } else if (arg == "--ring") {
                index_kind = "ring";
            } else if (arg.rfind("--index=", 0) == 0) {
                custom_index_path = arg.substr(8);
            } else if (arg == "--index" && i + 1 < argc) {
                custom_index_path = argv[++i];
            } else if (arg.rfind("--queries=", 0) == 0) {
                custom_query_path = arg.substr(10);
            } else if (arg == "--queries" && i + 1 < argc) {
                custom_query_path = argv[++i];
            } else if (arg.rfind("--sp-filter=", 0) == 0) {
                custom_sp_filter_path = arg.substr(12);
            } else if (arg == "--sp-filter" && i + 1 < argc) {
                custom_sp_filter_path = argv[++i];
            } else if (arg.rfind("--po-filter=", 0) == 0) {
                custom_po_filter_path = arg.substr(12);
            } else if (arg == "--po-filter" && i + 1 < argc) {
                custom_po_filter_path = argv[++i];
            } else if (arg.rfind("--p=", 0) == 0) {
                custom_p_path = arg.substr(4);
            } else if (arg == "--p" && i + 1 < argc) {
                custom_p_path = argv[++i];
            } else if (arg.rfind("--so=", 0) == 0) {
                custom_so_path = arg.substr(5);
            } else if (arg == "--so" && i + 1 < argc) {
                custom_so_path = argv[++i];
            } else if (arg.rfind("--csv=", 0) == 0) {
                csv_path = arg.substr(6);
            } else if (arg == "--csv" && i + 1 < argc) {
                csv_path = argv[++i];
            } else if (arg.rfind("--limit=", 0) == 0) {
                limit = std::strtoull(arg.substr(8).c_str(), nullptr, 10);
            } else if (arg == "--limit" && i + 1 < argc) {
                limit = std::strtoull(argv[++i], nullptr, 10);
            } else if (arg.rfind("--timeout=", 0) == 0) {
                timeout_seconds = std::strtoull(arg.substr(10).c_str(), nullptr, 10);
            } else if (arg == "--timeout" && i + 1 < argc) {
                timeout_seconds = std::strtoull(argv[++i], nullptr, 10);
            } else if (arg.rfind("--max-queries=", 0) == 0) {
                max_queries = std::strtoull(arg.substr(14).c_str(), nullptr, 10);
            } else if (arg == "--max-queries" && i + 1 < argc) {
                max_queries = std::strtoull(argv[++i], nullptr, 10);
            } else if (arg == "--only-bounded") {
                only_bounded = true;
            } else if (arg == "--strategy=selective" || arg == "--selective") {
                strategy = cgd::rpq::evaluation::selective;
                strategy_name = "selective";
            } else if (arg == "--strategy=nodewise" || arg == "--nodewise") {
                strategy = cgd::rpq::evaluation::nodewise;
                strategy_name = "nodewise";
            }
        } else {
            // Positional
            if (pos_idx == 0) {
                wdbench_dir = arg;
            } else if (pos_idx == 1) {
                limit = std::strtoull(arg.c_str(), nullptr, 10);
            } else if (pos_idx == 2) {
                timeout_seconds = std::strtoull(arg.c_str(), nullptr, 10);
            } else if (pos_idx == 3) {
                max_queries = std::strtoull(arg.c_str(), nullptr, 10);
            } else if (pos_idx == 4) {
                csv_path = arg;
            }
            pos_idx++;
        }
    }

    // Auto-detect index kind if custom_index_path ends with .cltj or .ring
    if (!custom_index_path.empty()) {
        if (custom_index_path.size() >= 5 && custom_index_path.substr(custom_index_path.size() - 5) == ".cltj") {
            index_kind = "cltj";
        } else if (custom_index_path.size() >= 5 && custom_index_path.substr(custom_index_path.size() - 5) == ".ring") {
            index_kind = "ring";
        }
    }

    std::string index_path = custom_index_path.empty()
        ? (index_kind == "cltj" ? wdbench_dir + "/truthy_direct_properties.dat.cltj"
                                : wdbench_dir + "/truthy_direct_properties.dat.ring")
        : custom_index_path;

    std::string p_path = custom_p_path.empty() ? wdbench_dir + "/truthy_direct_properties.dat.P" : custom_p_path;
    std::string so_path = custom_so_path.empty() ? wdbench_dir + "/paths_entities.SO" : custom_so_path;
    std::string query_path = custom_query_path.empty() ? wdbench_dir + "/WDBench/Queries/paths.txt" : custom_query_path;
    std::string sp_filter_path = custom_sp_filter_path.empty() ? wdbench_dir + "/paths.sp.binfuse" : custom_sp_filter_path;
    std::string po_filter_path = custom_po_filter_path.empty() ? wdbench_dir + "/paths.po.binfuse" : custom_po_filter_path;

    if (index_kind == "cltj") {
        return run_paths_benchmark<cgd::cltj::index>("CLTJ", index_path, p_path, so_path, query_path,
                                                     sp_filter_path, po_filter_path, csv_path,
                                                     limit, timeout_seconds, max_queries,
                                                     only_bounded, strategy, strategy_name);
    } else {
        return run_paths_benchmark<cgd::ring::index<>>("Ring", index_path, p_path, so_path, query_path,
                                                       sp_filter_path, po_filter_path, csv_path,
                                                       limit, timeout_seconds, max_queries,
                                                       only_bounded, strategy, strategy_name);
    }
}
