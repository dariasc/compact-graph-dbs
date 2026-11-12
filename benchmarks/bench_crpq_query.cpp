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
    if (value == "uni" || value == "unidirectional") {
        return cgd::rpq::reachability_mode::unidirectional;
    }
    if (value == "bidi" || value == "bidirectional") {
        return cgd::rpq::reachability_mode::bidirectional;
    }
    throw std::invalid_argument("reachability mode must be uni (unidirectional) or bidi (bidirectional)");
}

cgd::crpq::execution_strategy parse_execution_strategy(const std::string& value) {
    if (value == "streaming" || value == "lazy" || value == "eager") {
        return cgd::crpq::execution_strategy::streaming;
    }
    if (value == "table" || value == "table_join" || value == "table-join") {
        return cgd::crpq::execution_strategy::table_join;
    }
    if (value == "post" || value == "post_verify" || value == "post-verify" || value == "verify") {
        return cgd::crpq::execution_strategy::post_verify;
    }
    throw std::invalid_argument("execution strategy must be streaming, table_join, or post_verify");
}

std::string dictionary_path(const std::string& index_path, const std::string& dictionary_suffix) {
    const auto adjacent = index_path + dictionary_suffix;
    if (std::ifstream(adjacent)) {
        return adjacent;
    }
    const std::string index_suffixes[]{".c-uring", ".ring-sel", ".uncltj", ".xcltj",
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

enum class crpq_veo {
    adaptive,
    simple,
    iring,
    iring_adaptive
};

crpq_veo parse_crpq_veo(const std::string& value) {
    if (value == "adaptive") {
        return crpq_veo::adaptive;
    }
    if (value == "simple" || value == "global") {
        return crpq_veo::simple;
    }
    if (value == "iring" || value == "iring-global" || value == "simple-intersection") {
        return crpq_veo::iring;
    }
    if (value == "iring-adaptive" || value == "adaptive-intersection") {
        return crpq_veo::iring_adaptive;
    }
    throw std::invalid_argument("CRPQ VEO must be adaptive, global (simple), iring, or iring-adaptive");
}

template <class Index, template <class, class, class> class TripleIterator, class VariableOrdering>
int run_queries_with_veo(const std::string& index_path, const std::string& query_path, uint64_t limit, uint64_t timeout,
                         cgd::crpq::execution_strategy strategy,
                         cgd::rpq::evaluation rpq_evaluation, cgd::rpq::reachability_mode reachability_mode) {
    Index index;
    if (!sdsl::load_from_file(index, index_path)) {
        std::cerr << "Unable to load index: " << index_path << '\n';
        return 1;
    }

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
    using algorithm_type = cgd::crpq::algorithm<Index, iterator_type, VariableOrdering>;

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
            algorithm_type algorithm(parsed.query, index, parsed.predicates, strategy, rpq_evaluation, reachability_mode);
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
                crpq_veo veo) {
    using iterator_type = TripleIterator<Index, uint8_t, uint64_t>;
    switch (veo) {
        case crpq_veo::adaptive:
            return run_queries_with_veo<Index, TripleIterator, cgd::crpq::veo::adaptive<Index, iterator_type>>(
                index_path, query_path, limit, timeout, strategy, rpq_evaluation, reachability_mode);
        case crpq_veo::simple:
            return run_queries_with_veo<Index, TripleIterator, cgd::crpq::veo::simple<Index, iterator_type>>(
                index_path, query_path, limit, timeout, strategy, rpq_evaluation, reachability_mode);
        case crpq_veo::iring:
            return run_queries_with_veo<Index, TripleIterator, cgd::crpq::veo::iring<Index, iterator_type>>(
                index_path, query_path, limit, timeout, strategy, rpq_evaluation, reachability_mode);
        case crpq_veo::iring_adaptive:
            return run_queries_with_veo<Index, TripleIterator, cgd::crpq::veo::iring_adaptive<Index, iterator_type>>(
                index_path, query_path, limit, timeout, strategy, rpq_evaluation, reachability_mode);
    }
    return 1;
}

int dispatch(const std::string& index_path, const std::string& query_path, const std::string& index_kind,
             uint64_t limit, uint64_t timeout, cgd::crpq::execution_strategy strategy,
             cgd::rpq::evaluation rpq_evaluation, cgd::rpq::reachability_mode reachability_mode,
             crpq_veo veo) {
    if (index_kind == "cltj") {
        return run_queries<cgd::cltj::index, cgd::cltj::iterator>(index_path, query_path, limit, timeout,
                                                                  strategy, rpq_evaluation, reachability_mode, veo);
    }
    if (index_kind == "xcltj") {
        return run_queries<cgd::cltj::metatrie_index, cgd::cltj::metatrie_iterator>(
            index_path, query_path, limit, timeout, strategy, rpq_evaluation, reachability_mode, veo);
    }
    if (index_kind == "uncltj") {
        return run_queries<cgd::cltj::uncompressed_index, cgd::cltj::iterator>(index_path, query_path, limit, timeout,
                                                                               strategy, rpq_evaluation, reachability_mode, veo);
    }
    if (index_kind == "ring") {
        return run_queries<cgd::ring::index<>, cgd::ring::iterator>(index_path, query_path, limit, timeout,
                                                                    strategy, rpq_evaluation, reachability_mode, veo);
    }
    if (index_kind == "c-ring") {
        return run_queries<cgd::ring::compressed_index, cgd::ring::iterator>(index_path, query_path, limit, timeout,
                                                                             strategy, rpq_evaluation, reachability_mode, veo);
    }
    if (index_kind == "ring-sel") {
        return run_queries<cgd::ring::plain_index, cgd::ring::iterator>(index_path, query_path, limit, timeout,
                                                                        strategy, rpq_evaluation, reachability_mode, veo);
    }
    if (index_kind == "uring") {
        return run_queries<cgd::ring::unidirectional_index<>, cgd::ring::unidirectional_iterator>(
            index_path, query_path, limit, timeout, strategy, rpq_evaluation, reachability_mode, veo);
    }
    if (index_kind == "c-uring") {
        return run_queries<cgd::ring::compressed_unidirectional_index, cgd::ring::unidirectional_iterator>(
            index_path, query_path, limit, timeout, strategy, rpq_evaluation, reachability_mode, veo);
    }
    if (index_kind == "b-ring") {
        return run_queries<cgd::ring::byte_index, cgd::ring::iterator>(
            index_path, query_path, limit, timeout, strategy, rpq_evaluation, reachability_mode, veo);
    }
    if (index_kind == "b-uring") {
        return run_queries<cgd::ring::byte_unidirectional_index, cgd::ring::unidirectional_iterator>(
            index_path, query_path, limit, timeout, strategy, rpq_evaluation, reachability_mode, veo);
    }
    if (index_kind == "h-ring") {
        return run_queries<cgd::ring::hybrid_index, cgd::ring::iterator>(
            index_path, query_path, limit, timeout, strategy, rpq_evaluation, reachability_mode, veo);
    }
    if (index_kind == "h-uring") {
        return run_queries<cgd::ring::hybrid_unidirectional_index, cgd::ring::unidirectional_iterator>(
            index_path, query_path, limit, timeout, strategy, rpq_evaluation, reachability_mode, veo);
    }
    std::cerr << "Unsupported CRPQ index kind: " << index_kind << '\n';
    return 1;
}

} // namespace

int main(int argc, char** argv) {
    std::cout.setf(std::ios::unitbuf);
    if (argc < 4 || argc > 11) {
        std::cout << "Usage: " << argv[0]
                  << " <index> <queries> <index-kind> [limit] [timeout] [streaming|table_join|post_verify] [nodewise|selective|batched] [uni|bidi] [adaptive|global|iring|iring-adaptive]\n";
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
        for (int i = 6; i < argc; ++i) {
            const std::string arg = argv[i];
            if (arg == "streaming" || arg == "lazy" || arg == "eager" ||
                arg == "table" || arg == "table_join" || arg == "table-join" ||
                arg == "post" || arg == "post_verify" || arg == "post-verify" || arg == "verify") {
                strategy = parse_execution_strategy(arg);
            } else if (arg == "nodewise" || arg == "selective" || arg == "batched") {
                rpq_evaluation = parse_rpq_evaluation(arg);
            } else if (arg == "uni" || arg == "unidirectional" || arg == "bidi" || arg == "bidirectional") {
                reachability_mode = parse_reachability_mode(arg);
            } else if (arg == "adaptive" || arg == "simple" || arg == "global" ||
                       arg == "iring" || arg == "iring-global" || arg == "simple-intersection" ||
                       arg == "iring-adaptive" || arg == "adaptive-intersection") {
                veo = parse_crpq_veo(arg);
            } else {
                std::cerr << "Unknown option: " << arg << '\n';
                return 1;
            }
        }
        return dispatch(index_path, query_path, index_kind, limit, timeout, strategy,
                        rpq_evaluation, reachability_mode, veo);
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
