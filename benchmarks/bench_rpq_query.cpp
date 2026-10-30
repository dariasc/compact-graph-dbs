#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <fstream>
#include <iostream>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include <sdsl/io.hpp>

#include <cgd/core/filter.hpp>
#include <cgd/rpq/algorithm.hpp>
#include <cgd/cltj/index/metatrie.hpp>
#include <cgd/cltj/index/compact.hpp>
#include <cgd/ring/index.hpp>
#include <cgd/ring/unidirectional_index.hpp>

#include "rpq_query_driver.hpp"

namespace {

struct filter_options {
    std::string sp;
    std::string po;
    std::string so;
    std::string spo;

    bool has_any() const {
        return !sp.empty() || !po.empty() || !so.empty() || !spo.empty();
    }
    bool has_four() const {
        return !so.empty() || !spo.empty();
    }
};

template <class FilteredIndex>
bool load_filters(FilteredIndex& index, const filter_options& options) {
    if constexpr (FilteredIndex::config_type::has_sp) {
        if (!options.sp.empty() && !index.filter_sp().load(options.sp)) {
            std::cerr << "Unable to load SP filter: " << options.sp << std::endl;
            return false;
        }
    }
    if constexpr (FilteredIndex::config_type::has_po) {
        if (!options.po.empty() && !index.filter_po().load(options.po)) {
            std::cerr << "Unable to load PO filter: " << options.po << std::endl;
            return false;
        }
    }
    if constexpr (FilteredIndex::config_type::has_so) {
        if (!options.so.empty() && !index.filter_so().load(options.so)) {
            std::cerr << "Unable to load SO filter: " << options.so << std::endl;
            return false;
        }
    }
    if constexpr (FilteredIndex::config_type::has_spo) {
        if (!options.spo.empty() && !index.filter_spo().load(options.spo)) {
            std::cerr << "Unable to load SPO filter: " << options.spo << std::endl;
            return false;
        }
    }
    return true;
}

cgd::rpq::evaluation parse_evaluation(const std::string& value) {
    if (value == "nodewise") {
        return cgd::rpq::evaluation::nodewise;
    }
    if (value == "batched") {
        return cgd::rpq::evaluation::batched;
    }
    if (value == "selective") {
        return cgd::rpq::evaluation::selective;
    }
    throw std::invalid_argument("evaluation must be nodewise, selective, or batched");
}

bool has_bound_endpoint(const std::string& query_path) {
    std::ifstream input(query_path);
    std::string line;
    while (std::getline(input, line)) {
        auto comma = line.find(',');
        if (comma != std::string::npos && comma < 10) {
            bool all_digits = true;
            for (std::size_t i = 0; i < comma; ++i) {
                if (!std::isdigit(static_cast<unsigned char>(line[i])) && line[i] != ' ' && line[i] != '\t') {
                    all_digits = false;
                    break;
                }
            }
            if (all_digits) {
                line = line.substr(comma + 1);
            }
        }
        std::istringstream tokens(line);
        std::string first;
        std::string last;
        if (!(tokens >> first)) {
            continue;
        }
        last = first;
        for (std::string token; tokens >> token;) {
            last = std::move(token);
        }
        if (first.front() != '?' || last.front() != '?') {
            return true;
        }
    }
    return false;
}

std::string dictionary_path(const std::string& index_path, const std::string& dictionary_suffix) {
    const auto adjacent = index_path + dictionary_suffix;
    if (std::ifstream(adjacent)) {
        return adjacent;
    }
    const std::string index_suffixes[]{".c-uring", ".ring-sel", ".uncltj", ".xcltj",
                                       ".uring",   ".c-ring",   ".ring",   ".cltj"};
    for (const auto& index_suffix : index_suffixes) {
        if (index_path.size() >= index_suffix.size() &&
            index_path.compare(index_path.size() - index_suffix.size(), index_suffix.size(), index_suffix) == 0) {
            return index_path.substr(0, index_path.size() - index_suffix.size()) + dictionary_suffix;
        }
    }
    return adjacent;
}

template <class Index>
int execute_queries(Index& index, const std::string& index_path, const std::string& query_path,
                    uint64_t limit, uint64_t timeout, cgd::rpq::evaluation evaluation) {
    query_driver::id_map_type nodes;
    query_driver::id_map_type predicates;
    if (has_bound_endpoint(query_path)) {
        query_driver::load_id_map(dictionary_path(index_path, ".SO"), nodes);
    }
    query_driver::load_id_map(dictionary_path(index_path, ".P"), predicates);

    std::ifstream input(query_path);
    if (!input) {
        std::cerr << "Unable to load queries: " << query_path << std::endl;
        return 1;
    }

    uint64_t query_number = 0;
    query_driver::parsed_rpq parsed;
    while (query_driver::read_next_query(input, nodes, predicates, query_number, parsed)) {
        if (parsed.skip_flag) {
            std::cout << query_number << ";0;0" << std::endl;
            continue;
        }

        const auto left =
            parsed.flag_s ? cgd::rpq::term::constant(parsed.s_id) : cgd::rpq::term::variable(parsed.s_variable_id);
        const auto right =
            parsed.flag_o ? cgd::rpq::term::constant(parsed.o_id) : cgd::rpq::term::variable(parsed.o_variable_id);
        cgd::rpq::options options;
        options.result_limit = limit;
        options.timeout_seconds = timeout;
        options.strategy = evaluation;

        try {
            const auto start = std::chrono::high_resolution_clock::now();
            cgd::rpq::algorithm<Index> algorithm(index, parsed.query, parsed.pred_map);
            const auto result = algorithm.query(left, right, options);
            const auto stop = std::chrono::high_resolution_clock::now();
            const auto elapsed = std::chrono::duration_cast<std::chrono::nanoseconds>(stop - start).count();
            std::cout << query_number << ";" << result.pairs.size() << ";" << elapsed << std::endl;
        } catch (const std::exception& error) {
            std::cerr << "Query " << query_number << " error: " << error.what() << std::endl;
            std::cout << query_number << ";0;0" << std::endl;
        }
    }
    return 0;
}

template <class BaseIndex>
int run_queries(const std::string& index_path, const std::string& query_path, uint64_t limit, uint64_t timeout,
                cgd::rpq::evaluation evaluation, const filter_options& filters) {
    BaseIndex base_index;
    if (!sdsl::load_from_file(base_index, index_path)) {
        std::cerr << "Unable to load index: " << index_path << std::endl;
        return 1;
    }

    if (filters.has_four()) {
        using Filtered = cgd::filtered_index<BaseIndex, cgd::all_four_filters>;
        Filtered index(std::move(base_index));
        if (!load_filters(index, filters)) return 1;
        return execute_queries(index, index_path, query_path, limit, timeout, evaluation);
    }
    if (filters.has_any()) {
        using Filtered = cgd::filtered_index<BaseIndex, cgd::sp_po_filters>;
        Filtered index(std::move(base_index));
        if (!load_filters(index, filters)) return 1;
        return execute_queries(index, index_path, query_path, limit, timeout, evaluation);
    }
    return execute_queries(base_index, index_path, query_path, limit, timeout, evaluation);
}

int dispatch(const std::string& index_path, const std::string& query_path, const std::string& index_kind,
             uint64_t limit, uint64_t timeout, cgd::rpq::evaluation evaluation, const filter_options& filters) {
    if (index_kind == "cltj") {
        return run_queries<cgd::cltj::index>(index_path, query_path, limit, timeout, evaluation, filters);
    }
    if (index_kind == "xcltj") {
        return run_queries<cgd::cltj::metatrie_index>(index_path, query_path, limit, timeout, evaluation, filters);
    }
    if (index_kind == "uncltj") {
        return run_queries<cgd::cltj::uncompressed_index>(index_path, query_path, limit, timeout, evaluation, filters);
    }
    if (index_kind == "ring") {
        return run_queries<cgd::ring::index<>>(index_path, query_path, limit, timeout, evaluation, filters);
    }
    if (index_kind == "c-ring") {
        return run_queries<cgd::ring::compressed_index>(index_path, query_path, limit, timeout, evaluation, filters);
    }
    if (index_kind == "ring-sel") {
        return run_queries<cgd::ring::plain_index>(index_path, query_path, limit, timeout, evaluation, filters);
    }
    if (index_kind == "uring") {
        return run_queries<cgd::ring::unidirectional_index<>>(index_path, query_path, limit, timeout, evaluation, filters);
    }
    if (index_kind == "c-uring") {
        return run_queries<cgd::ring::compressed_unidirectional_index>(index_path, query_path, limit, timeout, evaluation, filters);
    }
    std::cerr << "Unsupported RPQ index kind: " << index_kind << std::endl;
    return 1;
}

} // namespace

int main(int argc, char** argv) {
    std::cout.setf(std::ios::unitbuf);
    std::vector<std::string> positional;
    filter_options filters;

    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "--filter-sp" && i + 1 < argc) {
            filters.sp = argv[++i];
        } else if (arg.rfind("--filter-sp=", 0) == 0) {
            filters.sp = arg.substr(12);
        } else if (arg == "--filter-po" && i + 1 < argc) {
            filters.po = argv[++i];
        } else if (arg.rfind("--filter-po=", 0) == 0) {
            filters.po = arg.substr(12);
        } else if (arg == "--filter-so" && i + 1 < argc) {
            filters.so = argv[++i];
        } else if (arg.rfind("--filter-so=", 0) == 0) {
            filters.so = arg.substr(12);
        } else if (arg == "--filter-spo" && i + 1 < argc) {
            filters.spo = argv[++i];
        } else if (arg.rfind("--filter-spo=", 0) == 0) {
            filters.spo = arg.substr(13);
        } else if (arg == "--help" || arg == "-h") {
            std::cout << "Usage: " << argv[0]
                      << " <index> <queries> <index-kind> [limit] [timeout] [nodewise|selective|batched]"
                      << " [--filter-sp <path>] [--filter-po <path>] [--filter-so <path>] [--filter-spo <path>]\n";
            return 0;
        } else if (!arg.empty() && arg[0] == '-') {
            std::cerr << "Unknown option: " << arg << std::endl;
            return 1;
        } else {
            positional.push_back(arg);
        }
    }

    if (positional.size() < 3 || positional.size() > 6) {
        std::cout << "Usage: " << argv[0]
                  << " <index> <queries> <index-kind> [limit] [timeout] [nodewise|selective|batched]"
                  << " [--filter-sp <path>] [--filter-po <path>] [--filter-so <path>] [--filter-spo <path>]\n";
        return 1;
    }

    const std::string index_path = positional[0];
    const std::string query_path = positional[1];
    const std::string index_kind = positional[2];
    const uint64_t limit = positional.size() > 3 ? std::strtoull(positional[3].c_str(), nullptr, 10) : std::numeric_limits<uint64_t>::max();
    const uint64_t timeout = positional.size() > 4 ? std::strtoull(positional[4].c_str(), nullptr, 10) : 600;
    try {
        const auto evaluation = parse_evaluation(positional.size() > 5 ? positional[5] : "nodewise");
        return dispatch(index_path, query_path, index_kind, limit, timeout, evaluation, filters);
    } catch (const std::exception& error) {
        std::cerr << error.what() << std::endl;
        return 1;
    }
}
