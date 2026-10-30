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
    if (!out) {
        throw std::runtime_error("Cannot open output file: " + path);
    }
    uint64_t bytes = filter.serialization_bytes();
    out.write(reinterpret_cast<const char*>(&bytes), sizeof(bytes));
    std::vector<char> buf(bytes);
    filter.serialize(buf.data());
    out.write(buf.data(), bytes);
}

std::string deduce_prefix(const std::string& ring_path) {
    if (ring_path.size() >= 5 && ring_path.substr(ring_path.size() - 5) == ".ring") {
        return ring_path.substr(0, ring_path.size() - 5);
    }
    return ring_path;
}

std::string deduce_p_path(const std::string& ring_path) {
    return deduce_prefix(ring_path) + ".P";
}

void print_usage(const char* prog) {
    std::cout << "Usage: " << prog << " <index.ring> [options]\n\n"
              << "Builds Binary Fuse Filters (SP, PO, SO, SPO) for RDF graphs using a Ring index.\n\n"
              << "Options:\n"
              << "  --type <sp,po|so,spo|all>    Filter set to build (default: sp,po)\n"
              << "  --prefix <path>              Output prefix for filters\n"
              << "  --sp-out <path>              Explicit output path for SP filter\n"
              << "  --po-out <path>              Explicit output path for PO filter\n"
              << "  --so-out <path>              Explicit output path for SO filter\n"
              << "  --spo-out <path>             Explicit output path for SPO filter\n"
              << "  --queries <path>             Restrict to predicates found in query file (subset mode)\n"
              << "  --p <path>                   Path to predicate dictionary (.P, default: deduced)\n"
              << "  --all                        Use ALL predicates across entire dataset (default)\n"
              << "  --help, -h                   Show this help message\n";
}

} // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        print_usage(argv[0]);
        return 1;
    }

    std::string ring_path;
    std::string type = "sp,po";
    std::string prefix;
    std::string sp_filter_path;
    std::string po_filter_path;
    std::string so_filter_path;
    std::string spo_filter_path;
    std::string query_path;
    std::string p_path;
    bool use_all_predicates = true;

    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "--help" || arg == "-h") {
            print_usage(argv[0]);
            return 0;
        } else if (arg == "--all") {
            use_all_predicates = true;
        } else if (arg == "--type" && i + 1 < argc) {
            type = argv[++i];
        } else if (arg.rfind("--type=", 0) == 0) {
            type = arg.substr(7);
        } else if (arg == "--prefix" && i + 1 < argc) {
            prefix = argv[++i];
        } else if (arg.rfind("--prefix=", 0) == 0) {
            prefix = arg.substr(9);
        } else if (arg == "--queries" && i + 1 < argc) {
            query_path = argv[++i];
            use_all_predicates = false;
        } else if (arg.rfind("--queries=", 0) == 0) {
            query_path = arg.substr(10);
            use_all_predicates = false;
        } else if (arg == "--p" && i + 1 < argc) {
            p_path = argv[++i];
        } else if (arg.rfind("--p=", 0) == 0) {
            p_path = arg.substr(4);
        } else if (arg == "--sp-out" && i + 1 < argc) {
            sp_filter_path = argv[++i];
        } else if (arg.rfind("--sp-out=", 0) == 0) {
            sp_filter_path = arg.substr(9);
        } else if (arg == "--po-out" && i + 1 < argc) {
            po_filter_path = argv[++i];
        } else if (arg.rfind("--po-out=", 0) == 0) {
            po_filter_path = arg.substr(9);
        } else if (arg == "--so-out" && i + 1 < argc) {
            so_filter_path = argv[++i];
        } else if (arg.rfind("--so-out=", 0) == 0) {
            so_filter_path = arg.substr(9);
        } else if (arg == "--spo-out" && i + 1 < argc) {
            spo_filter_path = argv[++i];
        } else if (arg.rfind("--spo-out=", 0) == 0) {
            spo_filter_path = arg.substr(10);
        } else if (!arg.empty() && arg[0] == '-') {
            std::cerr << "Unknown option: " << arg << std::endl;
            return 1;
        } else if (ring_path.empty()) {
            ring_path = arg;
        } else {
            std::cerr << "Unexpected extra positional argument: " << arg << std::endl;
            return 1;
        }
    }

    if (ring_path.empty()) {
        std::cerr << "Error: No Ring index specified." << std::endl;
        return 1;
    }

    if (prefix.empty()) {
        prefix = deduce_prefix(ring_path);
    }
    if (p_path.empty()) {
        p_path = deduce_p_path(ring_path);
    }

    bool build_sp = (type == "sp,po" || type == "all" || !sp_filter_path.empty());
    bool build_po = (type == "sp,po" || type == "all" || !po_filter_path.empty());
    bool build_so = (type == "so,spo" || type == "all" || !so_filter_path.empty());
    bool build_spo = (type == "so,spo" || type == "all" || !spo_filter_path.empty());

    if (sp_filter_path.empty()) sp_filter_path = prefix + ".sp.binfuse";
    if (po_filter_path.empty()) po_filter_path = prefix + ".po.binfuse";
    if (so_filter_path.empty()) so_filter_path = prefix + ".so.binfuse";
    if (spo_filter_path.empty()) spo_filter_path = prefix + ".spo.binfuse";

    std::vector<uint64_t> query_pids;
    if (!use_all_predicates) {
        std::cout << "Loading predicate dictionary from " << p_path << "..." << std::endl;
        std::unordered_map<std::string, uint64_t> p_map;
        std::ifstream p_file(p_path);
        if (!p_file) {
            std::cerr << "Error: Cannot open predicate dictionary: " << p_path << std::endl;
            return 1;
        }
        std::string line;
        while (std::getline(p_file, line)) {
            auto space = line.find(' ');
            if (space != std::string::npos) {
                uint64_t id = std::stoull(line.substr(0, space));
                std::string pred = line.substr(space + 1);
                p_map[pred] = id;
            }
        }
        std::cout << "Loaded " << p_map.size() << " predicates from dictionary." << std::endl;

        std::unordered_set<uint64_t> pids_set;
        std::ifstream q_file(query_path);
        if (!q_file) {
            std::cerr << "Error: Cannot open queries file: " << query_path << std::endl;
            return 1;
        }
        while (std::getline(q_file, line)) {
            std::size_t pos = 0;
            while ((pos = line.find('<', pos)) != std::string::npos) {
                std::size_t end = line.find('>', pos);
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
        std::cout << "Found " << query_pids.size() << " target predicates in query workload.\n" << std::endl;
    }

    std::cout << "Loading Ring index from " << ring_path << "..." << std::endl;
    auto t0 = std::chrono::high_resolution_clock::now();
    cgd::ring::index<> index;
    if (!sdsl::load_from_file(index, ring_path)) {
        std::cerr << "Error: Unable to load index from: " << ring_path << std::endl;
        return 1;
    }
    auto t1 = std::chrono::high_resolution_clock::now();
    double load_sec = std::chrono::duration_cast<std::chrono::milliseconds>(t1 - t0).count() / 1000.0;
    std::cout << "Index loaded in " << load_sec << " s (" << index.n_triples() << " triples, "
              << index.max_p() << " predicates, " << index.max_o() << " objects).\n" << std::endl;

    std::string temp_sp = sp_filter_path + ".keys.tmp";
    std::string temp_po = po_filter_path + ".keys.tmp";
    std::string temp_so = so_filter_path + ".keys.tmp";
    std::string temp_spo = spo_filter_path + ".keys.tmp";

    // 1. Extract SP keys
    uint64_t total_sp_keys = 0;
    if (build_sp) {
        std::remove(temp_sp.c_str());
        std::cout << "Extracting " << (use_all_predicates ? "ALL" : "subset") << " (S, P) pairs..." << std::endl;
        t0 = std::chrono::high_resolution_clock::now();
        const auto& bwt_s = index.s_spo();
        std::vector<uint32_t> s_buf;
        std::vector<uint64_t> batch_keys;
        batch_keys.reserve(10000000);

        uint64_t p_count = use_all_predicates ? index.max_p() : query_pids.size();
        for (uint64_t i = 0; i < p_count; ++i) {
            uint64_t pid = use_all_predicates ? (i + 1) : query_pids[i];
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
                write_keys_to_file(temp_sp, batch_keys);
                batch_keys.clear();
            }
        }
        if (!batch_keys.empty()) {
            total_sp_keys += batch_keys.size();
            write_keys_to_file(temp_sp, batch_keys);
            batch_keys.clear();
        }
        t1 = std::chrono::high_resolution_clock::now();
        double ext_sec = std::chrono::duration_cast<std::chrono::milliseconds>(t1 - t0).count() / 1000.0;
        std::cout << "  Extracted " << total_sp_keys << " unique (S, P) keys in " << ext_sec << " s.\n" << std::endl;
    }

    // 2. Extract PO keys
    uint64_t total_po_keys = 0;
    if (build_po) {
        std::remove(temp_po.c_str());
        std::cout << "Extracting " << (use_all_predicates ? "ALL" : "subset") << " (P, O) pairs..." << std::endl;
        t0 = std::chrono::high_resolution_clock::now();
        const auto& bwt_p = index.p_spo();
        std::vector<bool> is_target_pid;
        if (!use_all_predicates) {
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
                if (use_all_predicates || (p < is_target_pid.size() && is_target_pid[p])) {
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
                write_keys_to_file(temp_po, batch_keys);
                batch_keys.clear();
            }
        }
        if (!batch_keys.empty()) {
            total_po_keys += batch_keys.size();
            write_keys_to_file(temp_po, batch_keys);
            batch_keys.clear();
        }
        t1 = std::chrono::high_resolution_clock::now();
        double ext_sec = std::chrono::duration_cast<std::chrono::milliseconds>(t1 - t0).count() / 1000.0;
        std::cout << "  Extracted " << total_po_keys << " unique (P, O) keys in " << ext_sec << " s.\n" << std::endl;
    }

    // 3. Extract SO and SPO keys
    uint64_t total_so_keys = 0;
    uint64_t total_spo_keys = 0;
    if (build_so || build_spo) {
        std::remove(temp_so.c_str());
        std::remove(temp_spo.c_str());
        std::cout << "Extracting " << (use_all_predicates ? "ALL" : "subset") << " (S, O) and (S, P, O) keys..." << std::endl;
        t0 = std::chrono::high_resolution_clock::now();
        const auto& bwt_s = index.s_spo();
        const auto& bwt_o = index.o_spo();
        std::vector<uint64_t> so_batch;
        std::vector<uint64_t> spo_batch;
        so_batch.reserve(10000000);
        spo_batch.reserve(10000000);

        uint64_t p_count = use_all_predicates ? index.max_p() : query_pids.size();
        for (uint64_t i = 0; i < p_count; ++i) {
            uint64_t pid = use_all_predicates ? (i + 1) : query_pids[i];
            if (pid > index.max_p()) continue;

            uint64_t beg = bwt_s.get_C(pid);
            uint64_t end = bwt_s.get_C(pid + 1);
            if (beg >= end) continue;

            for (uint64_t j = beg; j < end; ++j) {
                uint64_t s = bwt_s.get_wm()[j];
                uint64_t rank_s = bwt_s.get_wm().rank(j, s);
                uint64_t pos_o = bwt_o.get_C(s) + rank_s;
                uint64_t o = bwt_o.get_wm()[pos_o];

                if (build_so) so_batch.push_back(cgd::detail::hash_pair(s, o));
                if (build_spo) spo_batch.push_back(cgd::detail::hash_triple(s, pid, o));

                if (so_batch.size() >= 10000000 || spo_batch.size() >= 10000000) {
                    if (build_so) {
                        total_so_keys += so_batch.size();
                        write_keys_to_file(temp_so, so_batch);
                        so_batch.clear();
                    }
                    if (build_spo) {
                        total_spo_keys += spo_batch.size();
                        write_keys_to_file(temp_spo, spo_batch);
                        spo_batch.clear();
                    }
                }
            }
        }
        if (!so_batch.empty()) {
            total_so_keys += so_batch.size();
            write_keys_to_file(temp_so, so_batch);
            so_batch.clear();
        }
        if (!spo_batch.empty()) {
            total_spo_keys += spo_batch.size();
            write_keys_to_file(temp_spo, spo_batch);
            spo_batch.clear();
        }
        t1 = std::chrono::high_resolution_clock::now();
        double ext_sec = std::chrono::duration_cast<std::chrono::milliseconds>(t1 - t0).count() / 1000.0;
        std::cout << "  Extracted " << total_so_keys << " (S, O) keys and " << total_spo_keys
                  << " (S, P, O) keys in " << ext_sec << " s.\n" << std::endl;
    }

    // Free Ring index from RAM before constructing filters
    std::cout << "Freeing Ring index from RAM to minimize peak memory..." << std::endl;
    index = cgd::ring::index<>();

    // Build filters
    if (build_sp) {
        std::cout << "Building filter_sp (" << total_sp_keys << " keys)..." << std::endl;
        t0 = std::chrono::high_resolution_clock::now();
        std::vector<uint64_t> sp_keys = read_keys_from_file(temp_sp);
        std::remove(temp_sp.c_str());

        binfuse::filter8 filter_sp(sp_keys);
        sp_keys.clear();
        sp_keys.shrink_to_fit();

        save_fuse_filter(filter_sp, sp_filter_path);
        t1 = std::chrono::high_resolution_clock::now();
        double build_sec = std::chrono::duration_cast<std::chrono::milliseconds>(t1 - t0).count() / 1000.0;
        std::cout << "  -> filter_sp built and saved to " << sp_filter_path
                  << " (" << filter_sp.serialization_bytes() / (1024.0 * 1024.0) << " MB) in "
                  << build_sec << " s." << std::endl;
    }

    if (build_po) {
        std::cout << "Building filter_po (" << total_po_keys << " keys)..." << std::endl;
        t0 = std::chrono::high_resolution_clock::now();
        std::vector<uint64_t> po_keys = read_keys_from_file(temp_po);
        std::remove(temp_po.c_str());

        binfuse::filter8 filter_po(po_keys);
        po_keys.clear();
        po_keys.shrink_to_fit();

        save_fuse_filter(filter_po, po_filter_path);
        t1 = std::chrono::high_resolution_clock::now();
        double build_sec = std::chrono::duration_cast<std::chrono::milliseconds>(t1 - t0).count() / 1000.0;
        std::cout << "  -> filter_po built and saved to " << po_filter_path
                  << " (" << filter_po.serialization_bytes() / (1024.0 * 1024.0) << " MB) in "
                  << build_sec << " s." << std::endl;
    }

    if (build_so) {
        std::cout << "Deduplicating and building filter_so..." << std::endl;
        t0 = std::chrono::high_resolution_clock::now();
        std::vector<uint64_t> so_keys = read_keys_from_file(temp_so);
        std::remove(temp_so.c_str());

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
                  << build_sec << " s." << std::endl;
    }

    if (build_spo) {
        std::cout << "Deduplicating and building filter_spo..." << std::endl;
        t0 = std::chrono::high_resolution_clock::now();
        std::vector<uint64_t> spo_keys = read_keys_from_file(temp_spo);
        std::remove(temp_spo.c_str());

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
                  << build_sec << " s." << std::endl;
    }

    std::cout << "\nAll requested filters built successfully!\n";
    return 0;
}
