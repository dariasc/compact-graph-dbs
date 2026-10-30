#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <sdsl/io.hpp>
#include <binfuse/filter.hpp>
#include <cgd/core/filter.hpp>
#include <cgd/ring/index.hpp>

namespace {

void write_keys_to_file(const std::string& path, const std::vector<uint64_t>& keys) {
    std::ofstream out(path, std::ios::binary | std::ios::app);
    if (!keys.empty()) {
        out.write(reinterpret_cast<const char*>(keys.data()), keys.size() * sizeof(uint64_t));
    }
}

std::vector<uint64_t> read_keys_from_file(const std::string& path) {
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in) {
        throw std::runtime_error("Cannot open temporary file: " + path);
    }
    std::streamsize bytes = in.tellg();
    in.seekg(0, std::ios::beg);
    std::vector<uint64_t> keys(bytes / sizeof(uint64_t));
    if (!keys.empty()) {
        in.read(reinterpret_cast<char*>(keys.data()), bytes);
    }
    return keys;
}

void save_fuse_filter(const binfuse::filter8& filter, const std::string& path) {
    std::ofstream out(path, std::ios::binary);
    uint64_t bytes = filter.serialization_bytes();
    out.write(reinterpret_cast<const char*>(&bytes), sizeof(bytes));
    std::vector<char> buf(bytes);
    filter.serialize(buf.data());
    out.write(buf.data(), bytes);
}

} // namespace

int main(int argc, char** argv) {
    std::string wdbench_dir = "/home/arias/msc/wdbench";
    std::string ring_path = "";
    std::string p_path = "";
    std::string query_path = "";
    std::string sp_filter_path = "";
    std::string po_filter_path = "";
    bool use_all_pairs = true;

    // Parse command line arguments
    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "--help" || arg == "-h") {
            std::cout << "Usage: " << argv[0] << " [options] [wdbench_dir]\n\n"
                      << "Builds Binary Fuse Filters (SP and PO) for RDF graphs.\n"
                      << "By default, builds over ALL pairs in the entire graph (no subsetting).\n\n"
                      << "Options:\n"
                      << "  --all                      Use ALL pairs across the entire dataset (default)\n"
                      << "  --queries <path>           Restrict to predicates found in query file (subset mode)\n"
                      << "  --index <path>             Explicit path to Ring index (.ring)\n"
                      << "  --p <path>                 Path to predicate dictionary (.P, needed if --queries used)\n"
                      << "  --sp-out <path>            Output path for SP filter (default: paths.sp.binfuse)\n"
                      << "  --po-out <path>            Output path for PO filter (default: paths.po.binfuse)\n"
                      << "  --help, -h                 Show this help message\n";
            return 0;
        } else if (arg == "--all") {
            use_all_pairs = true;
        } else if (arg.rfind("--queries=", 0) == 0) {
            query_path = arg.substr(10);
            use_all_pairs = false;
        } else if (arg == "--queries" && i + 1 < argc) {
            query_path = argv[++i];
            use_all_pairs = false;
        } else if (arg.rfind("--subset=", 0) == 0) {
            query_path = arg.substr(9);
            use_all_pairs = false;
        } else if (arg == "--subset" && i + 1 < argc) {
            query_path = argv[++i];
            use_all_pairs = false;
        } else if (arg.rfind("--index=", 0) == 0) {
            ring_path = arg.substr(8);
        } else if (arg == "--index" && i + 1 < argc) {
            ring_path = argv[++i];
        } else if (arg.rfind("--p=", 0) == 0) {
            p_path = arg.substr(4);
        } else if (arg == "--p" && i + 1 < argc) {
            p_path = argv[++i];
        } else if (arg.rfind("--sp-out=", 0) == 0) {
            sp_filter_path = arg.substr(9);
        } else if (arg == "--sp-out" && i + 1 < argc) {
            sp_filter_path = argv[++i];
        } else if (arg.rfind("--po-out=", 0) == 0) {
            po_filter_path = arg.substr(9);
        } else if (arg == "--po-out" && i + 1 < argc) {
            po_filter_path = argv[++i];
        } else if (arg.rfind("-", 0) != 0) {
            wdbench_dir = arg;
        }
    }

    if (ring_path.empty()) ring_path = wdbench_dir + "/truthy_direct_properties.dat.ring";
    if (p_path.empty()) p_path = wdbench_dir + "/truthy_direct_properties.dat.P";
    if (sp_filter_path.empty()) sp_filter_path = wdbench_dir + "/paths.sp.binfuse";
    if (po_filter_path.empty()) po_filter_path = wdbench_dir + "/paths.po.binfuse";

    std::cout << "======================================================================\n"
              << "  Building Binary Fuse Filters (SP + PO)\n"
              << "======================================================================\n"
              << "  Mode:        " << (use_all_pairs ? "ALL PAIRS (entire graph)" : "SUBSET (queries only)") << "\n"
              << "  Index:       " << ring_path << "\n";
    if (!use_all_pairs) {
        std::cout << "  Queries:     " << query_path << "\n";
    }
    std::cout << "  SP Output:   " << sp_filter_path << "\n"
              << "  PO Output:   " << po_filter_path << "\n"
              << "======================================================================\n" << std::endl;

    std::vector<uint64_t> query_pids;
    if (!use_all_pairs) {
        std::cout << "[1/4] Loading P dictionary and parsing query predicates..." << std::endl;
        std::unordered_map<std::string, uint64_t> p_map;
        {
            std::ifstream f(p_path);
            std::string line;
            while (std::getline(f, line)) {
                auto space = line.find(' ');
                if (space != std::string::npos) {
                    p_map[line.substr(space + 1)] = std::stoull(line.substr(0, space));
                }
            }
        }
        std::cout << "  Loaded " << p_map.size() << " predicates from dictionary." << std::endl;

        std::unordered_set<uint64_t> pids_set;
        std::ifstream f(query_path);
        std::string line;
        while (std::getline(f, line)) {
            size_t pos = 0;
            while ((pos = line.find("<http://www.wikidata.org/prop/direct/", pos)) != std::string::npos) {
                size_t end = line.find('>', pos);
                if (end == std::string::npos) break;
                std::string pred = line.substr(pos, end - pos + 1);
                auto it = p_map.find(pred);
                if (it != p_map.end()) {
                    pids_set.insert(it->second);
                }
                pos = end + 1;
            }
        }
        query_pids.assign(pids_set.begin(), pids_set.end());
        std::sort(query_pids.begin(), query_pids.end());
        std::cout << "  Found " << query_pids.size() << " active predicates in query workload.\n" << std::endl;
    }

    // 1. Load Ring Index
    std::cout << "[1/4] Loading Ring index from " << ring_path << "..." << std::endl;
    auto t0 = std::chrono::high_resolution_clock::now();
    cgd::ring::index<> index;
    if (!sdsl::load_from_file(index, ring_path)) {
        std::cerr << "Error: Unable to load index from: " << ring_path << std::endl;
        return 1;
    }
    auto t1 = std::chrono::high_resolution_clock::now();
    double load_sec = std::chrono::duration_cast<std::chrono::milliseconds>(t1 - t0).count() / 1000.0;
    std::cout << "  Index loaded in " << load_sec << " s (" << index.n_triples() << " triples, "
              << index.max_p() << " predicates, " << index.max_o() << " objects).\n" << std::endl;

    // Temporary files for zero-peak-memory construction
    std::string temp_sp_path = sp_filter_path + ".keys.tmp";
    std::string temp_po_path = po_filter_path + ".keys.tmp";
    std::remove(temp_sp_path.c_str());
    std::remove(temp_po_path.c_str());

    // 2. Extract (S, P) keys
    std::cout << "[2/4] Extracting " << (use_all_pairs ? "ALL" : "subset") << " (S, P) pairs..." << std::endl;
    t0 = std::chrono::high_resolution_clock::now();
    uint64_t total_sp_keys = 0;
    {
        const auto& bwt_s = index.s_spo();
        std::vector<uint32_t> s_buf;
        std::vector<uint64_t> batch_keys;
        batch_keys.reserve(10000000);

        uint64_t p_count = use_all_pairs ? index.max_p() : query_pids.size();
        for (uint64_t i = 0; i < p_count; ++i) {
            uint64_t pid = use_all_pairs ? (i + 1) : query_pids[i];
            if (pid > index.max_p()) continue;

            uint64_t beg = bwt_s.get_C(pid);
            uint64_t end = bwt_s.get_C(pid + 1);
            if (beg >= end) continue;

            s_buf.clear();
            s_buf.reserve(end - beg);
            for (uint64_t pos = beg; pos < end; ++pos) {
                s_buf.push_back(bwt_s.get_wm()[pos]);
            }
            std::sort(s_buf.begin(), s_buf.end());
            s_buf.erase(std::unique(s_buf.begin(), s_buf.end()), s_buf.end());

            for (uint32_t s : s_buf) {
                batch_keys.push_back(cgd::detail::hash_pair(s, pid));
            }

            if (batch_keys.size() >= 10000000) {
                total_sp_keys += batch_keys.size();
                write_keys_to_file(temp_sp_path, batch_keys);
                batch_keys.clear();
            }
        }
        if (!batch_keys.empty()) {
            total_sp_keys += batch_keys.size();
            write_keys_to_file(temp_sp_path, batch_keys);
            batch_keys.clear();
        }
    }
    t1 = std::chrono::high_resolution_clock::now();
    double ext_sp_sec = std::chrono::duration_cast<std::chrono::milliseconds>(t1 - t0).count() / 1000.0;
    std::cout << "  Extracted " << total_sp_keys << " unique (S, P) keys in " << ext_sp_sec << " s.\n" << std::endl;

    // 3. Extract (P, O) keys
    std::cout << "[3/4] Extracting " << (use_all_pairs ? "ALL" : "subset") << " (P, O) pairs..." << std::endl;
    t0 = std::chrono::high_resolution_clock::now();
    uint64_t total_po_keys = 0;
    {
        const auto& bwt_p = index.p_spo();
        std::vector<bool> is_target_pid;
        if (!use_all_pairs) {
            is_target_pid.assign(index.max_p() + 1, false);
            for (uint64_t pid : query_pids) {
                if (pid <= index.max_p()) is_target_pid[pid] = true;
            }
        }

        std::vector<uint32_t> p_buf;
        std::vector<uint64_t> batch_keys;
        batch_keys.reserve(10000000);
        uint64_t max_o = index.max_o();

        for (uint64_t o = 1; o <= max_o; ++o) {
            uint64_t beg = bwt_p.get_C(o);
            uint64_t end = bwt_p.get_C(o + 1);
            if (beg >= end) continue;

            p_buf.clear();
            for (uint64_t pos = beg; pos < end; ++pos) {
                uint64_t p = bwt_p.get_wm()[pos];
                if (use_all_pairs || (p < is_target_pid.size() && is_target_pid[p])) {
                    p_buf.push_back(p);
                }
            }
            if (p_buf.empty()) continue;

            std::sort(p_buf.begin(), p_buf.end());
            p_buf.erase(std::unique(p_buf.begin(), p_buf.end()), p_buf.end());

            for (uint32_t p : p_buf) {
                batch_keys.push_back(cgd::detail::hash_pair(p, o));
            }

            if (batch_keys.size() >= 10000000) {
                total_po_keys += batch_keys.size();
                write_keys_to_file(temp_po_path, batch_keys);
                batch_keys.clear();
            }
        }
        if (!batch_keys.empty()) {
            total_po_keys += batch_keys.size();
            write_keys_to_file(temp_po_path, batch_keys);
            batch_keys.clear();
        }
    }
    t1 = std::chrono::high_resolution_clock::now();
    double ext_po_sec = std::chrono::duration_cast<std::chrono::milliseconds>(t1 - t0).count() / 1000.0;
    std::cout << "  Extracted " << total_po_keys << " unique (P, O) keys in " << ext_po_sec << " s.\n" << std::endl;

    // 4. Release Index from RAM completely before building binary fuse filters!
    std::cout << "[4/4] Freeing Ring index from RAM to ensure minimum peak memory..." << std::endl;
    index = cgd::ring::index<>();

    // 4a. Build filter_sp
    std::cout << "  Building filter_sp (" << total_sp_keys << " keys)..." << std::endl;
    t0 = std::chrono::high_resolution_clock::now();
    {
        std::vector<uint64_t> sp_keys = read_keys_from_file(temp_sp_path);
        std::remove(temp_sp_path.c_str());

        binfuse::filter8 filter_sp(sp_keys);
        sp_keys.clear();
        sp_keys.shrink_to_fit();

        save_fuse_filter(filter_sp, sp_filter_path);
        t1 = std::chrono::high_resolution_clock::now();
        double build_sp_sec = std::chrono::duration_cast<std::chrono::milliseconds>(t1 - t0).count() / 1000.0;
        std::cout << "  -> filter_sp built and saved to " << sp_filter_path
                  << " (" << filter_sp.serialization_bytes() / (1024.0 * 1024.0) << " MB) in "
                  << build_sp_sec << " s." << std::endl;
    }

    // 4b. Build filter_po
    std::cout << "  Building filter_po (" << total_po_keys << " keys)..." << std::endl;
    t0 = std::chrono::high_resolution_clock::now();
    {
        std::vector<uint64_t> po_keys = read_keys_from_file(temp_po_path);
        std::remove(temp_po_path.c_str());

        binfuse::filter8 filter_po(po_keys);
        po_keys.clear();
        po_keys.shrink_to_fit();

        save_fuse_filter(filter_po, po_filter_path);
        t1 = std::chrono::high_resolution_clock::now();
        double build_po_sec = std::chrono::duration_cast<std::chrono::milliseconds>(t1 - t0).count() / 1000.0;
        std::cout << "  -> filter_po built and saved to " << po_filter_path
                  << " (" << filter_po.serialization_bytes() / (1024.0 * 1024.0) << " MB) in "
                  << build_po_sec << " s." << std::endl;
    }

    std::cout << "\n======================================================================\n"
              << "  Filter Generation Completed Successfully!\n"
              << "======================================================================\n";
    return 0;
}
