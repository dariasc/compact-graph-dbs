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
    std::string so_filter_path = "";
    std::string spo_filter_path = "";
    bool use_all_pairs = true;

    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "--help" || arg == "-h") {
            std::cout << "Usage: " << argv[0] << " [options] [wdbench_dir]\n\n"
                      << "Builds Binary Fuse Filters (SO and SPO) for RDF graphs.\n"
                      << "By default, builds over ALL pairs and triples in the entire graph (no subsetting).\n\n"
                      << "Options:\n"
                      << "  --all                      Use ALL pairs/triples across the entire dataset (default)\n"
                      << "  --queries <path>           Restrict to predicates found in query file (subset mode)\n"
                      << "  --index <path>             Explicit path to Ring index (.ring)\n"
                      << "  --p <path>                 Path to predicate dictionary (.P, needed if --queries used)\n"
                      << "  --so-out <path>            Output path for SO filter (default: paths.so.binfuse)\n"
                      << "  --spo-out <path>           Output path for SPO filter (default: paths.spo.binfuse)\n"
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
        } else if (arg.rfind("--so-out=", 0) == 0) {
            so_filter_path = arg.substr(9);
        } else if (arg == "--so-out" && i + 1 < argc) {
            so_filter_path = argv[++i];
        } else if (arg.rfind("--spo-out=", 0) == 0) {
            spo_filter_path = arg.substr(10);
        } else if (arg == "--spo-out" && i + 1 < argc) {
            spo_filter_path = argv[++i];
        } else if (arg.rfind("-", 0) != 0) {
            wdbench_dir = arg;
        }
    }

    if (ring_path.empty()) ring_path = wdbench_dir + "/truthy_direct_properties.dat.ring";
    if (p_path.empty()) p_path = wdbench_dir + "/truthy_direct_properties.dat.P";
    if (so_filter_path.empty()) so_filter_path = wdbench_dir + "/paths.so.binfuse";
    if (spo_filter_path.empty()) spo_filter_path = wdbench_dir + "/paths.spo.binfuse";

    std::cout << "======================================================================\n"
              << "  Building Binary Fuse Filters (SO + SPO)\n"
              << "======================================================================\n"
              << "  Mode:        " << (use_all_pairs ? "ALL PAIRS/TRIPLES (entire graph)" : "SUBSET (queries only)") << "\n"
              << "  Index:       " << ring_path << "\n";
    if (!use_all_pairs) {
        std::cout << "  Queries:     " << query_path << "\n";
    }
    std::cout << "  SO Output:   " << so_filter_path << "\n"
              << "  SPO Output:  " << spo_filter_path << "\n"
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

    // 1. Load Ring index
    std::cout << "[1/4] Loading Ring index from " << ring_path << "..." << std::endl;
    auto t0 = std::chrono::high_resolution_clock::now();
    cgd::ring::index<> index;
    if (!sdsl::load_from_file(index, ring_path)) {
        std::cerr << "Error: Unable to load ring index from: " << ring_path << std::endl;
        return 1;
    }
    auto t1 = std::chrono::high_resolution_clock::now();
    double load_sec = std::chrono::duration_cast<std::chrono::milliseconds>(t1 - t0).count() / 1000.0;
    std::cout << "  Ring index loaded in " << load_sec << " s (" << index.n_triples() << " triples).\n" << std::endl;

    const auto& bwt_s = index.s_spo();
    const auto& bwt_o = index.o_spo();

    std::string temp_so_path = so_filter_path + ".keys.tmp";
    std::string temp_spo_path = spo_filter_path + ".keys.tmp";
    std::remove(temp_so_path.c_str());
    std::remove(temp_spo_path.c_str());

    // 2. Extract keys
    std::cout << "[2/4] Extracting " << (use_all_pairs ? "ALL" : "subset") << " (S, O) and (S, P, O) keys..." << std::endl;
    t0 = std::chrono::high_resolution_clock::now();
    uint64_t total_so_keys = 0;
    uint64_t total_spo_keys = 0;
    {
        std::vector<uint64_t> so_batch;
        std::vector<uint64_t> spo_batch;
        so_batch.reserve(10000000);
        spo_batch.reserve(10000000);

        uint64_t p_count = use_all_pairs ? index.max_p() : query_pids.size();
        for (uint64_t i = 0; i < p_count; ++i) {
            uint64_t pid = use_all_pairs ? (i + 1) : query_pids[i];
            if (pid > index.max_p()) continue;

            uint64_t beg = bwt_s.get_C(pid);
            uint64_t end = bwt_s.get_C(pid + 1);
            if (beg >= end) continue;

            for (uint64_t j = beg; j < end; ++j) {
                uint64_t s = bwt_s.get_wm()[j];
                uint64_t rank_s = bwt_s.get_wm().rank(j, s);
                uint64_t pos_o = bwt_o.get_C(s) + rank_s;
                uint64_t o = bwt_o.get_wm()[pos_o];

                so_batch.push_back(cgd::detail::hash_pair(s, o));
                spo_batch.push_back(cgd::detail::hash_triple(s, pid, o));

                if (so_batch.size() >= 10000000) {
                    total_so_keys += so_batch.size();
                    total_spo_keys += spo_batch.size();
                    write_keys_to_file(temp_so_path, so_batch);
                    write_keys_to_file(temp_spo_path, spo_batch);
                    so_batch.clear();
                    spo_batch.clear();
                }
            }
        }
        if (!so_batch.empty()) {
            total_so_keys += so_batch.size();
            total_spo_keys += spo_batch.size();
            write_keys_to_file(temp_so_path, so_batch);
            write_keys_to_file(temp_spo_path, spo_batch);
            so_batch.clear();
            spo_batch.clear();
        }
    }
    t1 = std::chrono::high_resolution_clock::now();
    double ext_sec = std::chrono::duration_cast<std::chrono::milliseconds>(t1 - t0).count() / 1000.0;
    std::cout << "  Extracted " << total_so_keys << " (S, O) keys and " << total_spo_keys
              << " (S, P, O) keys in " << ext_sec << " s.\n" << std::endl;

    // 3. Free Ring index before constructing filters!
    std::cout << "[3/4] Freeing Ring index from RAM to ensure minimum peak memory..." << std::endl;
    index = cgd::ring::index<>();

    // 4a. Build filter_so
    std::cout << "[4a/4] Deduplicating and building filter_so..." << std::endl;
    t0 = std::chrono::high_resolution_clock::now();
    {
        std::vector<uint64_t> so_keys = read_keys_from_file(temp_so_path);
        std::remove(temp_so_path.c_str());

        std::sort(so_keys.begin(), so_keys.end());
        so_keys.erase(std::unique(so_keys.begin(), so_keys.end()), so_keys.end());
        std::cout << "  Unique (S, O) keys: " << so_keys.size() << std::endl;

        binfuse::filter8 filter_so(so_keys);
        so_keys.clear();
        so_keys.shrink_to_fit();

        save_fuse_filter(filter_so, so_filter_path);
        t1 = std::chrono::high_resolution_clock::now();
        double build_sec = std::chrono::duration_cast<std::chrono::milliseconds>(t1 - t0).count() / 1000.0;
        std::cout << "  -> filter_so built and saved to " << so_filter_path
                  << " (" << filter_so.serialization_bytes() / (1024.0 * 1024.0) << " MB) in "
                  << build_sec << " s.\n" << std::endl;
    }

    // 4b. Build filter_spo
    std::cout << "[4b/4] Deduplicating and building filter_spo..." << std::endl;
    t0 = std::chrono::high_resolution_clock::now();
    {
        std::vector<uint64_t> spo_keys = read_keys_from_file(temp_spo_path);
        std::remove(temp_spo_path.c_str());

        std::sort(spo_keys.begin(), spo_keys.end());
        spo_keys.erase(std::unique(spo_keys.begin(), spo_keys.end()), spo_keys.end());
        std::cout << "  Unique (S, P, O) keys: " << spo_keys.size() << std::endl;

        binfuse::filter8 filter_spo(spo_keys);
        spo_keys.clear();
        spo_keys.shrink_to_fit();

        save_fuse_filter(filter_spo, spo_filter_path);
        t1 = std::chrono::high_resolution_clock::now();
        double build_sec = std::chrono::duration_cast<std::chrono::milliseconds>(t1 - t0).count() / 1000.0;
        std::cout << "  -> filter_spo built and saved to " << spo_filter_path
                  << " (" << filter_spo.serialization_bytes() / (1024.0 * 1024.0) << " MB) in "
                  << build_sec << " s.\n" << std::endl;
    }

    std::cout << "======================================================================\n"
              << "  Filter Generation Completed Successfully!\n"
              << "======================================================================\n";
    return 0;
}
