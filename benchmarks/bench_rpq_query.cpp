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

#include <cgd/rpq/algorithm.hpp>
#include <cgd/cltj/index/metatrie.hpp>
#include <cgd/cltj/index/compact.hpp>
#include <cgd/ring/index.hpp>
#include <cgd/ring/unidirectional_index.hpp>

#include "rpq_query_driver.hpp"

namespace {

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
    const std::string index_suffixes[]{".cb-uring", ".cb-ring", ".c-uring", ".ring-sel", ".uncltj", ".xcltj",
                                       ".b-uring", ".b-ring", ".h-uring", ".h-ring",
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
                cgd::rpq::evaluation evaluation, bool numeric_ids) {
    Index index;
    if (!sdsl::load_from_file(index, index_path)) {
        std::cerr << "Unable to load index: " << index_path << std::endl;
        return 1;
    }

    query_driver::id_map_type nodes;
    query_driver::id_map_type predicates;
    const auto p_path = dictionary_path(index_path, ".P");
    const auto so_path = dictionary_path(index_path, ".SO");
    if (!numeric_ids && !std::ifstream(p_path)) {
        numeric_ids = true;
    }
    if (!numeric_ids) {
        if (has_bound_endpoint(query_path)) {
            query_driver::load_id_map(so_path, nodes);
        }
        query_driver::load_id_map(p_path, predicates);
    }

    std::ifstream input(query_path);
    if (!input) {
        std::cerr << "Unable to load queries: " << query_path << std::endl;
        return 1;
    }

    uint64_t query_number = 0;
    query_driver::parsed_rpq parsed;
    while (query_driver::read_next_query(input, nodes, predicates, query_number, parsed, numeric_ids)) {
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

int dispatch(const std::string& index_path, const std::string& query_path, const std::string& index_kind,
             uint64_t limit, uint64_t timeout, cgd::rpq::evaluation evaluation, bool numeric_ids) {
    if (index_kind == "cltj") {
        return run_queries<cgd::cltj::index>(index_path, query_path, limit, timeout, evaluation, numeric_ids);
    }
    if (index_kind == "xcltj") {
        return run_queries<cgd::cltj::metatrie_index>(index_path, query_path, limit, timeout, evaluation, numeric_ids);
    }
    if (index_kind == "uncltj") {
        return run_queries<cgd::cltj::uncompressed_index>(index_path, query_path, limit, timeout, evaluation, numeric_ids);
    }
    if (index_kind == "ring") {
        return run_queries<cgd::ring::index<>>(index_path, query_path, limit, timeout, evaluation, numeric_ids);
    }
    if (index_kind == "c-ring") {
        return run_queries<cgd::ring::compressed_index>(index_path, query_path, limit, timeout, evaluation, numeric_ids);
    }
    if (index_kind == "ring-sel") {
        return run_queries<cgd::ring::plain_index>(index_path, query_path, limit, timeout, evaluation, numeric_ids);
    }
    if (index_kind == "uring") {
        return run_queries<cgd::ring::unidirectional_index<>>(index_path, query_path, limit, timeout, evaluation, numeric_ids);
    }
    if (index_kind == "c-uring") {
        return run_queries<cgd::ring::compressed_unidirectional_index>(index_path, query_path, limit, timeout, evaluation, numeric_ids);
    }
    if (index_kind == "b-ring") {
        return run_queries<cgd::ring::byte_index>(index_path, query_path, limit, timeout, evaluation, numeric_ids);
    }
    if (index_kind == "b-uring") {
        return run_queries<cgd::ring::byte_unidirectional_index>(index_path, query_path, limit, timeout, evaluation, numeric_ids);
    }
    if (index_kind == "cb-ring") {
        return run_queries<cgd::ring::compressed_byte_index>(index_path, query_path, limit, timeout, evaluation, numeric_ids);
    }
    if (index_kind == "cb-uring") {
        return run_queries<cgd::ring::compressed_byte_unidirectional_index>(index_path, query_path, limit, timeout, evaluation, numeric_ids);
    }
    if (index_kind == "h-ring") {
        return run_queries<cgd::ring::hybrid_index>(index_path, query_path, limit, timeout, evaluation, numeric_ids);
    }
    if (index_kind == "h-uring") {
        return run_queries<cgd::ring::hybrid_unidirectional_index>(index_path, query_path, limit, timeout, evaluation, numeric_ids);
    }
    std::cerr << "Unsupported RPQ index kind: " << index_kind << std::endl;
    return 1;
}

} // namespace

int main(int argc, char** argv) {
    std::cout.setf(std::ios::unitbuf);
    if (argc < 4 || argc > 8) {
        std::cout << "Usage: " << argv[0]
                  << " <index> <queries> <index-kind> [limit] [timeout] [nodewise|selective|batched] [--ids]" << std::endl;
        return 1;
    }

    const std::string index_path = argv[1];
    const std::string query_path = argv[2];
    const std::string index_kind = argv[3];
    const uint64_t limit = argc > 4 ? std::strtoull(argv[4], nullptr, 10) : std::numeric_limits<uint64_t>::max();
    const uint64_t timeout = argc > 5 ? std::strtoull(argv[5], nullptr, 10) : 600;
    try {
        cgd::rpq::evaluation evaluation = cgd::rpq::evaluation::nodewise;
        bool numeric_ids = false;
        for (int i = 6; i < argc; ++i) {
            const std::string arg = argv[i];
            if (arg == "--ids") {
                numeric_ids = true;
            } else {
                evaluation = parse_evaluation(arg);
            }
        }
        return dispatch(index_path, query_path, index_kind, limit, timeout, evaluation, numeric_ids);
    } catch (const std::exception& error) {
        std::cerr << error.what() << std::endl;
        return 1;
    }
}
