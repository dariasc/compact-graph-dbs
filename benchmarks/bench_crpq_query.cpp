#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <fstream>
#include <iostream>
#include <string>

#include <sdsl/io.hpp>

#include <cgd/cltj/index/compact.hpp>
#include <cgd/cltj/index/metatrie.hpp>
#include <cgd/cltj/query/iterator.hpp>
#include <cgd/cltj/query/metatrie_iterator.hpp>
#include <cgd/crpq.hpp>
#include <cgd/ltj/results/collector.hpp>
#include <cgd/ring/index.hpp>
#include <cgd/ring/query/iterator.hpp>
#include <cgd/ring/query/unidirectional_iterator.hpp>
#include <cgd/ring/unidirectional_index.hpp>

#include "crpq_query_driver.hpp"

namespace {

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
    if (value == "uni") {
        return cgd::rpq::reachability_mode::unidirectional;
    }
    if (value == "bidi") {
        return cgd::rpq::reachability_mode::bidirectional;
    }
    throw std::invalid_argument("reachability mode must be uni or bidi");
}

cgd::crpq::execution_strategy parse_execution_strategy(const std::string& value) {
    if (value == "streaming") {
        return cgd::crpq::execution_strategy::streaming;
    }
    if (value == "table_join") {
        return cgd::crpq::execution_strategy::table_join;
    }
    if (value == "post_verify") {
        return cgd::crpq::execution_strategy::post_verify;
    }
    throw std::invalid_argument("execution strategy must be streaming, table_join, or post_verify");
}

std::string dictionary_path(const std::string& index_path, const std::string& dictionary_suffix) {
    const auto adjacent = index_path + dictionary_suffix;
    if (std::ifstream(adjacent)) {
        return adjacent;
    }
    const std::string index_suffixes[]{".cb-uring", ".cb-ring", ".c-uring", ".ring-sel", ".uncltj", ".xcltj",
                                       ".b-uring", ".b-ring",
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

enum class crpq_veo {
    adaptive,
    simple
};

enum class crpq_predictor {
    scalar,
    intersection
};

crpq_veo parse_crpq_veo(const std::string& value) {
    if (value == "adaptive") {
        return crpq_veo::adaptive;
    }
    if (value == "global") {
        return crpq_veo::simple;
    }
    throw std::invalid_argument("CRPQ VEO must be adaptive or global");
}

crpq_predictor parse_crpq_predictor(const std::string& value) {
    if (value == "scalar") {
        return crpq_predictor::scalar;
    }
    if (value == "intersection") {
        return crpq_predictor::intersection;
    }
    throw std::invalid_argument("CRPQ predictor must be scalar or intersection");
}

cgd::ltj::producer_mode parse_producer_mode(const std::string& value) {
    if (value == "dynamic") {
        return cgd::ltj::producer_mode::dynamic;
    }
    if (value == "always-filter") {
        return cgd::ltj::producer_mode::always_filter;
    }
    if (value == "always-producer") {
        return cgd::ltj::producer_mode::always_producer;
    }
    throw std::invalid_argument("Producer mode must be dynamic, always-filter, or always-producer");
}

template <class Index, template <class, class, class> class TripleIterator, class VariableOrdering>
int run_queries_with_veo(const std::string& index_path, const std::string& query_path, uint64_t limit, uint64_t timeout,
                         cgd::crpq::execution_strategy strategy,
                         cgd::rpq::evaluation rpq_evaluation, cgd::rpq::reachability_mode reachability_mode,
                         cgd::ltj::producer_mode producer_mode, bool numeric_ids, bool enable_guards) {
    Index index;
    if (!sdsl::load_from_file(index, index_path)) {
        std::cerr << "Unable to load index: " << index_path << '\n';
        return 1;
    }

    crpq_query_driver::id_map_type nodes;
    crpq_query_driver::id_map_type predicates;
    const auto so_path = dictionary_path(index_path, ".SO");
    const auto p_path = dictionary_path(index_path, ".P");
    if (!numeric_ids && !std::ifstream(so_path) && !std::ifstream(p_path)) {
        numeric_ids = true;
    }
    if (!numeric_ids) {
        if (!load_id_map(so_path, nodes) || !load_id_map(p_path, predicates)) {
            return 1;
        }
    }

    std::ifstream input(query_path);
    if (!input) {
        std::cerr << "Unable to load queries: " << query_path << '\n';
        return 1;
    }

    using iterator_type = TripleIterator<Index, uint8_t, uint64_t>;
    using algorithm_type = cgd::crpq::algorithm<Index, iterator_type, VariableOrdering>;
    using results_type = cgd::ltj::results::collector<typename algorithm_type::tuple_type>;

    uint64_t query_number = 0;
    crpq_query_driver::parsed_crpq parsed;
    while (crpq_query_driver::read_next_query(input, nodes, predicates, query_number, parsed, numeric_ids)) {
        if (parsed.skip_flag) {
            std::cerr << query_path << ':' << query_number << ": " << parsed.error << '\n';
            std::cout << query_number << ";0;0" << std::endl;
            continue;
        }

        try {
            results_type results;
            const auto start = std::chrono::high_resolution_clock::now();
            algorithm_type algorithm(parsed.query, index, parsed.predicates, strategy, rpq_evaluation,
                                     reachability_mode, enable_guards);
            algorithm.set_producer_mode(producer_mode);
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

template <class Index, template <class, class, class> class TripleIterator>
int run_queries(const std::string& index_path, const std::string& query_path, uint64_t limit, uint64_t timeout,
                cgd::crpq::execution_strategy strategy,
                cgd::rpq::evaluation rpq_evaluation, cgd::rpq::reachability_mode reachability_mode,
                crpq_veo veo, crpq_predictor predictor, cgd::ltj::producer_mode producer_mode, bool numeric_ids,
                bool enable_guards) {
    using iterator_type = TripleIterator<Index, uint8_t, uint64_t>;
    using iring_predictor = cgd::crpq::veo::intersection_predictor<Index, iterator_type>;
    if (predictor == crpq_predictor::intersection) {
        if (veo == crpq_veo::adaptive) {
            return run_queries_with_veo<Index, TripleIterator,
                                        cgd::crpq::veo::adaptive<Index, iterator_type, iring_predictor>>(
                index_path, query_path, limit, timeout, strategy, rpq_evaluation, reachability_mode, producer_mode,
                numeric_ids, enable_guards);
        }
        return run_queries_with_veo<Index, TripleIterator,
                                    cgd::crpq::veo::simple<Index, iterator_type, iring_predictor>>(
            index_path, query_path, limit, timeout, strategy, rpq_evaluation, reachability_mode, producer_mode,
            numeric_ids, enable_guards);
    }
    if (veo == crpq_veo::adaptive) {
        return run_queries_with_veo<Index, TripleIterator, cgd::crpq::veo::adaptive<Index, iterator_type>>(
            index_path, query_path, limit, timeout, strategy, rpq_evaluation, reachability_mode, producer_mode,
            numeric_ids, enable_guards);
    }
    return run_queries_with_veo<Index, TripleIterator, cgd::crpq::veo::simple<Index, iterator_type>>(
        index_path, query_path, limit, timeout, strategy, rpq_evaluation, reachability_mode, producer_mode,
        numeric_ids, enable_guards);
}

int dispatch(const std::string& index_path, const std::string& query_path, const std::string& index_kind,
             uint64_t limit, uint64_t timeout, cgd::crpq::execution_strategy strategy,
             cgd::rpq::evaluation rpq_evaluation, cgd::rpq::reachability_mode reachability_mode,
             crpq_veo veo, crpq_predictor predictor, cgd::ltj::producer_mode producer_mode, bool numeric_ids,
             bool enable_guards) {
    if (index_kind == "cltj") {
        return run_queries<cgd::cltj::index, cgd::cltj::iterator>(index_path, query_path, limit, timeout,
                                                                  strategy, rpq_evaluation, reachability_mode, veo,
                                                                  predictor, producer_mode, numeric_ids, enable_guards);
    }
    if (index_kind == "xcltj") {
        return run_queries<cgd::cltj::metatrie_index, cgd::cltj::metatrie_iterator>(
            index_path, query_path, limit, timeout, strategy, rpq_evaluation, reachability_mode, veo, predictor,
            producer_mode, numeric_ids, enable_guards);
    }
    if (index_kind == "uncltj") {
        return run_queries<cgd::cltj::uncompressed_index, cgd::cltj::iterator>(index_path, query_path, limit, timeout,
                                                                               strategy, rpq_evaluation,
                                                                               reachability_mode, veo, predictor,
                                                                               producer_mode, numeric_ids, enable_guards);
    }
    if (index_kind == "ring") {
        return run_queries<cgd::ring::index<>, cgd::ring::iterator>(index_path, query_path, limit, timeout,
                                                                    strategy, rpq_evaluation, reachability_mode, veo,
                                                                    predictor, producer_mode, numeric_ids, enable_guards);
    }
    if (index_kind == "c-ring") {
        return run_queries<cgd::ring::compressed_index, cgd::ring::iterator>(index_path, query_path, limit, timeout,
                                                                             strategy, rpq_evaluation,
                                                                             reachability_mode, veo, predictor,
                                                                             producer_mode, numeric_ids, enable_guards);
    }
    if (index_kind == "ring-sel") {
        return run_queries<cgd::ring::plain_index, cgd::ring::iterator>(index_path, query_path, limit, timeout,
                                                                        strategy, rpq_evaluation, reachability_mode,
                                                                        veo, predictor, producer_mode, numeric_ids, enable_guards);
    }
    if (index_kind == "uring") {
        return run_queries<cgd::ring::unidirectional_index<>, cgd::ring::unidirectional_iterator>(
            index_path, query_path, limit, timeout, strategy, rpq_evaluation, reachability_mode, veo, predictor,
            producer_mode, numeric_ids, enable_guards);
    }
    if (index_kind == "c-uring") {
        return run_queries<cgd::ring::compressed_unidirectional_index, cgd::ring::unidirectional_iterator>(
            index_path, query_path, limit, timeout, strategy, rpq_evaluation, reachability_mode, veo, predictor,
            producer_mode, numeric_ids, enable_guards);
    }
    if (index_kind == "b-ring") {
        return run_queries<cgd::ring::byte_index, cgd::ring::iterator>(
            index_path, query_path, limit, timeout, strategy, rpq_evaluation, reachability_mode, veo, predictor,
            producer_mode, numeric_ids, enable_guards);
    }
    if (index_kind == "b-uring") {
        return run_queries<cgd::ring::byte_unidirectional_index, cgd::ring::unidirectional_iterator>(
            index_path, query_path, limit, timeout, strategy, rpq_evaluation, reachability_mode, veo, predictor,
            producer_mode, numeric_ids, enable_guards);
    }
    if (index_kind == "cb-ring") {
        return run_queries<cgd::ring::compressed_byte_index, cgd::ring::iterator>(
            index_path, query_path, limit, timeout, strategy, rpq_evaluation, reachability_mode, veo, predictor,
            producer_mode, numeric_ids, enable_guards);
    }
    if (index_kind == "cb-uring") {
        return run_queries<cgd::ring::compressed_byte_unidirectional_index, cgd::ring::unidirectional_iterator>(
            index_path, query_path, limit, timeout, strategy, rpq_evaluation, reachability_mode, veo, predictor,
            producer_mode, numeric_ids, enable_guards);
    }
    std::cerr << "Unsupported CRPQ index kind: " << index_kind << '\n';
    return 1;
}

} // namespace

int main(int argc, char** argv) {
    std::cout.setf(std::ios::unitbuf);
    if (argc < 4 || argc > 15) {
        std::cout << "Usage: " << argv[0]
                  << " <index> <queries> <index-kind> [limit] [timeout] [streaming|table_join|post_verify] [nodewise|selective|batched] [uni|bidi] [adaptive|global] [scalar|intersection] [dynamic|always-filter|always-producer] [--ids] [--no-guards]\n";
        return 1;
    }

    const std::string index_path = argv[1];
    const std::string query_path = argv[2];
    const std::string index_kind = argv[3];
    const uint64_t limit = argc > 4 ? std::strtoull(argv[4], nullptr, 10) : 0;
    const uint64_t timeout = argc > 5 ? std::strtoull(argv[5], nullptr, 10) : 600;
    try {
        cgd::crpq::execution_strategy strategy = cgd::crpq::execution_strategy::streaming;
        cgd::rpq::evaluation rpq_evaluation = cgd::rpq::evaluation::nodewise;
        cgd::rpq::reachability_mode reachability_mode = cgd::rpq::reachability_mode::unidirectional;
        crpq_veo veo = crpq_veo::adaptive;
        crpq_predictor predictor = crpq_predictor::scalar;
        cgd::ltj::producer_mode producer_mode = cgd::ltj::producer_mode::dynamic;
        bool numeric_ids = false;
        bool enable_guards = true;
        for (int i = 6; i < argc; ++i) {
            const std::string arg = argv[i];
            if (arg == "--ids") {
                numeric_ids = true;
            } else if (arg == "--no-guards") {
                enable_guards = false;
            } else if (arg == "streaming" || arg == "table_join" || arg == "post_verify") {
                strategy = parse_execution_strategy(arg);
            } else if (arg == "nodewise" || arg == "selective" || arg == "batched") {
                rpq_evaluation = parse_rpq_evaluation(arg);
            } else if (arg == "uni" || arg == "bidi") {
                reachability_mode = parse_reachability_mode(arg);
            } else if (arg == "adaptive" || arg == "global") {
                veo = parse_crpq_veo(arg);
            } else if (arg == "scalar" || arg == "intersection") {
                predictor = parse_crpq_predictor(arg);
            } else if (arg == "dynamic" || arg == "always-filter" || arg == "always-producer") {
                producer_mode = parse_producer_mode(arg);
            } else {
                std::cerr << "Unknown option: " << arg << '\n';
                return 1;
            }
        }
        return dispatch(index_path, query_path, index_kind, limit, timeout, strategy,
                        rpq_evaluation, reachability_mode, veo, predictor, producer_mode, numeric_ids, enable_guards);
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
