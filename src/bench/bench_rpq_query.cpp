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

#include <sdsl/io.hpp>

#include <api/rpq.hpp>
#include <index/cltj_index_metatrie.hpp>
#include <index/cltj_index_spo_lite.hpp>
#include <index/ring/ring.hpp>
#include <index/ring/uring.hpp>

#include "rpq_query_driver.hpp"

namespace {

rpq::rpq_evaluation parse_evaluation(const std::string& value) {
    if (value == "nodewise") {
        return rpq::rpq_evaluation::nodewise;
    }
    if (value == "batched") {
        return rpq::rpq_evaluation::batched;
    }
    if (value == "selective") {
        return rpq::rpq_evaluation::selective;
    }
    throw std::invalid_argument("evaluation must be nodewise, selective, or batched");
}

bool has_bound_endpoint(const std::string& query_path) {
    std::ifstream input(query_path);
    std::string line;
    while (std::getline(input, line)) {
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
int run_queries(const std::string& index_path, const std::string& query_path, uint64_t limit, uint64_t timeout,
                rpq::rpq_evaluation evaluation) {
    Index index;
    if (!sdsl::load_from_file(index, index_path)) {
        std::cerr << "Unable to load index: " << index_path << std::endl;
        return 1;
    }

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
            parsed.flag_s ? rpq::rpq_term::constant(parsed.s_id) : rpq::rpq_term::variable(parsed.s_variable_id);
        const auto right =
            parsed.flag_o ? rpq::rpq_term::constant(parsed.o_id) : rpq::rpq_term::variable(parsed.o_variable_id);
        rpq::rpq_options options;
        options.result_limit = limit;
        options.timeout_seconds = timeout;
        options.evaluation = evaluation;

        const auto start = std::chrono::high_resolution_clock::now();
        rpq::rpq_algorithm<Index> algorithm(index, parsed.query, parsed.pred_map);
        const auto result = algorithm.query(left, right, options);
        const auto stop = std::chrono::high_resolution_clock::now();
        const auto elapsed = std::chrono::duration_cast<std::chrono::nanoseconds>(stop - start).count();
        std::cout << query_number << ";" << result.pairs.size() << ";" << elapsed << std::endl;
    }
    return 0;
}

int dispatch(const std::string& index_path, const std::string& query_path, const std::string& index_kind,
             uint64_t limit, uint64_t timeout, rpq::rpq_evaluation evaluation) {
    if (index_kind == "cltj") {
        return run_queries<cltj::compact_ltj>(index_path, query_path, limit, timeout, evaluation);
    }
    if (index_kind == "xcltj") {
        return run_queries<cltj::compact_ltj_metatrie>(index_path, query_path, limit, timeout, evaluation);
    }
    if (index_kind == "uncltj") {
        return run_queries<cltj::uncompact_ltj>(index_path, query_path, limit, timeout, evaluation);
    }
    if (index_kind == "ring") {
        return run_queries<ring::ring<>>(index_path, query_path, limit, timeout, evaluation);
    }
    if (index_kind == "c-ring") {
        return run_queries<ring::c_ring>(index_path, query_path, limit, timeout, evaluation);
    }
    if (index_kind == "ring-sel") {
        return run_queries<ring::ring_sel>(index_path, query_path, limit, timeout, evaluation);
    }
    if (index_kind == "uring") {
        return run_queries<ring::uring<>>(index_path, query_path, limit, timeout, evaluation);
    }
    if (index_kind == "c-uring") {
        return run_queries<ring::c_uring>(index_path, query_path, limit, timeout, evaluation);
    }
    std::cerr << "Unsupported RPQ index kind: " << index_kind << std::endl;
    return 1;
}

} // namespace

int main(int argc, char** argv) {
    if (argc < 4 || argc > 7) {
        std::cout << "Usage: " << argv[0]
                  << " <index> <queries> <index-kind> [limit] [timeout] [nodewise|selective|batched]" << std::endl;
        return 1;
    }

    const std::string index_path = argv[1];
    const std::string query_path = argv[2];
    const std::string index_kind = argv[3];
    const uint64_t limit = argc > 4 ? std::strtoull(argv[4], nullptr, 10) : std::numeric_limits<uint64_t>::max();
    const uint64_t timeout = argc > 5 ? std::strtoull(argv[5], nullptr, 10) : 600;
    try {
        const auto evaluation = parse_evaluation(argc > 6 ? argv[6] : "nodewise");
        return dispatch(index_path, query_path, index_kind, limit, timeout, evaluation);
    } catch (const std::exception& error) {
        std::cerr << error.what() << std::endl;
        return 1;
    }
}
