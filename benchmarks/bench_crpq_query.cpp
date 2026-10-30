#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

#include <sdsl/io.hpp>

#include <cgd/cltj/index/compact.hpp>
#include <cgd/cltj/index/metatrie.hpp>
#include <cgd/cltj/query/iterator.hpp>
#include <cgd/cltj/query/metatrie_iterator.hpp>
#include <cgd/core/filter.hpp>
#include <cgd/crpq.hpp>
#include <cgd/ring/index.hpp>
#include <cgd/ring/query/iterator.hpp>
#include <cgd/ring/query/unidirectional_iterator.hpp>
#include <cgd/ring/unidirectional_index.hpp>

#include "crpq_query_driver.hpp"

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

cgd::crpq::path_evaluation parse_path_evaluation(const std::string& value) {
    if (value == "lazy") {
        return cgd::crpq::path_evaluation::lazy;
    }
    if (value == "eager") {
        return cgd::crpq::path_evaluation::eager;
    }
    throw std::invalid_argument("path evaluation must be lazy or eager");
}

cgd::rpq::evaluation parse_rpq_evaluation(const std::string& value) {
    if (value == "nodewise") {
        return cgd::rpq::evaluation::nodewise;
    }
    if (value == "batched") {
        return cgd::rpq::evaluation::batched;
    }
    if (value == "selective") {
        return cgd::rpq::evaluation::selective;
    }
    throw std::invalid_argument("RPQ evaluation must be nodewise, selective, or batched");
}

cgd::rpq::reachability_mode parse_reachability_mode(const std::string& value) {
    if (value == "uni" || value == "unidirectional") {
        return cgd::rpq::reachability_mode::unidirectional;
    }
    if (value == "bidi" || value == "bidirectional") {
        return cgd::rpq::reachability_mode::bidirectional;
    }
    throw std::invalid_argument("reachability mode must be uni (unidirectional) or bidi (bidirectional)");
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

bool load_id_map(const std::string& path, crpq_query_driver::id_map_type& map) {
    std::ifstream input(path);
    if (!input) {
        std::cerr << "Unable to load dictionary: " << path << '\n';
        return false;
    }

    uint64_t id = 0;
    std::string value;
    while (input >> id) {
        if (input.peek() == ' ') {
            input.get();
        }
        if (!std::getline(input, value) || value.empty()) {
            std::cerr << "Malformed dictionary: " << path << '\n';
            return false;
        }
        map[value] = id;
    }
    if (!input.eof()) {
        std::cerr << "Malformed dictionary: " << path << '\n';
        return false;
    }
    return true;
}

class result_counter {
  private:
    uint64_t m_size = 0;

  public:
    template <class Tuple> void add(const Tuple&) {
        ++m_size;
    }

    uint64_t size() const {
        return m_size;
    }
};

template <class Index, template <class, class, class> class TripleIterator>
int execute_queries(Index& index, const std::string& index_path, const std::string& query_path,
                    uint64_t limit, uint64_t timeout, cgd::crpq::path_evaluation path_evaluation,
                    cgd::rpq::evaluation rpq_evaluation, cgd::rpq::reachability_mode reachability_mode) {
    crpq_query_driver::id_map_type nodes;
    crpq_query_driver::id_map_type predicates;
    if (!load_id_map(dictionary_path(index_path, ".SO"), nodes) ||
        !load_id_map(dictionary_path(index_path, ".P"), predicates)) {
        return 1;
    }

    std::ifstream input(query_path);
    if (!input) {
        std::cerr << "Unable to load queries: " << query_path << '\n';
        return 1;
    }

    using iterator_type = TripleIterator<Index, uint8_t, uint64_t>;
    using algorithm_type = cgd::crpq::algorithm<Index, iterator_type>;

    uint64_t query_number = 0;
    crpq_query_driver::parsed_crpq parsed;
    while (crpq_query_driver::read_next_query(input, nodes, predicates, query_number, parsed)) {
        if (parsed.skip_flag) {
            std::cerr << query_path << ':' << query_number << ": " << parsed.error << '\n';
            std::cout << query_number << ";0;0" << std::endl;
            continue;
        }

        try {
            result_counter results;
            const auto start = std::chrono::high_resolution_clock::now();
            algorithm_type algorithm(parsed.query, index, parsed.predicates, path_evaluation, rpq_evaluation,
                                     reachability_mode);
            algorithm.join(results, limit, timeout);
            const auto stop = std::chrono::high_resolution_clock::now();
            const auto elapsed = std::chrono::duration_cast<std::chrono::nanoseconds>(stop - start).count();
            std::cout << query_number << ';' << results.size() << ';' << elapsed << std::endl;
        } catch (const std::exception& error) {
            std::cerr << query_path << ':' << query_number << ": " << error.what() << '\n';
            std::cout << query_number << ";0;0" << std::endl;
        }
    }
    return 0;
}

template <class BaseIndex, template <class, class, class> class TripleIterator>
int run_queries(const std::string& index_path, const std::string& query_path, uint64_t limit, uint64_t timeout,
                cgd::crpq::path_evaluation path_evaluation, cgd::rpq::evaluation rpq_evaluation,
                cgd::rpq::reachability_mode reachability_mode, const filter_options& filters) {
    BaseIndex base_index;
    if (!sdsl::load_from_file(base_index, index_path)) {
        std::cerr << "Unable to load index: " << index_path << '\n';
        return 1;
    }

    if (filters.has_four()) {
        using Filtered = cgd::filtered_index<BaseIndex, cgd::all_four_filters>;
        Filtered index(std::move(base_index));
        if (!load_filters(index, filters)) return 1;
        return execute_queries<Filtered, TripleIterator>(index, index_path, query_path, limit, timeout,
                                                         path_evaluation, rpq_evaluation, reachability_mode);
    }
    if (filters.has_any()) {
        using Filtered = cgd::filtered_index<BaseIndex, cgd::sp_po_filters>;
        Filtered index(std::move(base_index));
        if (!load_filters(index, filters)) return 1;
        return execute_queries<Filtered, TripleIterator>(index, index_path, query_path, limit, timeout,
                                                         path_evaluation, rpq_evaluation, reachability_mode);
    }
    return execute_queries<BaseIndex, TripleIterator>(base_index, index_path, query_path, limit, timeout,
                                                      path_evaluation, rpq_evaluation, reachability_mode);
}

int dispatch(const std::string& index_path, const std::string& query_path, const std::string& index_kind,
             uint64_t limit, uint64_t timeout, cgd::crpq::path_evaluation path_evaluation,
             cgd::rpq::evaluation rpq_evaluation, cgd::rpq::reachability_mode reachability_mode,
             const filter_options& filters) {
    if (index_kind == "cltj") {
        return run_queries<cgd::cltj::index, cgd::cltj::iterator>(
            index_path, query_path, limit, timeout, path_evaluation, rpq_evaluation, reachability_mode, filters);
    }
    if (index_kind == "xcltj") {
        return run_queries<cgd::cltj::metatrie_index, cgd::cltj::metatrie_iterator>(
            index_path, query_path, limit, timeout, path_evaluation, rpq_evaluation, reachability_mode, filters);
    }
    if (index_kind == "uncltj") {
        return run_queries<cgd::cltj::uncompressed_index, cgd::cltj::iterator>(
            index_path, query_path, limit, timeout, path_evaluation, rpq_evaluation, reachability_mode, filters);
    }
    if (index_kind == "ring") {
        return run_queries<cgd::ring::index<>, cgd::ring::iterator>(
            index_path, query_path, limit, timeout, path_evaluation, rpq_evaluation, reachability_mode, filters);
    }
    if (index_kind == "c-ring") {
        return run_queries<cgd::ring::compressed_index, cgd::ring::iterator>(
            index_path, query_path, limit, timeout, path_evaluation, rpq_evaluation, reachability_mode, filters);
    }
    if (index_kind == "ring-sel") {
        return run_queries<cgd::ring::plain_index, cgd::ring::iterator>(
            index_path, query_path, limit, timeout, path_evaluation, rpq_evaluation, reachability_mode, filters);
    }
    if (index_kind == "uring") {
        return run_queries<cgd::ring::unidirectional_index<>, cgd::ring::unidirectional_iterator>(
            index_path, query_path, limit, timeout, path_evaluation, rpq_evaluation, reachability_mode, filters);
    }
    if (index_kind == "c-uring") {
        return run_queries<cgd::ring::compressed_unidirectional_index, cgd::ring::unidirectional_iterator>(
            index_path, query_path, limit, timeout, path_evaluation, rpq_evaluation, reachability_mode, filters);
    }
    std::cerr << "Unsupported CRPQ index kind: " << index_kind << '\n';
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
                      << " <index> <queries> <index-kind> [limit] [timeout] [lazy|eager] "
                         "[nodewise|selective|batched] [uni|bidi]"
                      << " [--filter-sp <path>] [--filter-po <path>] [--filter-so <path>] [--filter-spo <path>]\n";
            return 0;
        } else if (!arg.empty() && arg[0] == '-') {
            std::cerr << "Unknown option: " << arg << std::endl;
            return 1;
        } else {
            positional.push_back(arg);
        }
    }

    if (positional.size() < 3 || positional.size() > 8) {
        std::cout << "Usage: " << argv[0]
                  << " <index> <queries> <index-kind> [limit] [timeout] [lazy|eager] "
                     "[nodewise|selective|batched] [uni|bidi]"
                  << " [--filter-sp <path>] [--filter-po <path>] [--filter-so <path>] [--filter-spo <path>]\n";
        return 1;
    }

    const std::string index_path = positional[0];
    const std::string query_path = positional[1];
    const std::string index_kind = positional[2];
    const uint64_t limit = positional.size() > 3 ? std::strtoull(positional[3].c_str(), nullptr, 10) : 0;
    const uint64_t timeout = positional.size() > 4 ? std::strtoull(positional[4].c_str(), nullptr, 10) : 600;
    try {
        const auto path_evaluation = parse_path_evaluation(positional.size() > 5 ? positional[5] : "lazy");
        const auto rpq_evaluation = parse_rpq_evaluation(positional.size() > 6 ? positional[6] : "nodewise");
        const auto reachability_mode = parse_reachability_mode(positional.size() > 7 ? positional[7] : "uni");
        return dispatch(index_path, query_path, index_kind, limit, timeout, path_evaluation, rpq_evaluation,
                        reachability_mode, filters);
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
