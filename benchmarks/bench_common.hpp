#ifndef CLTJ_BENCH_COMMON_HPP
#define CLTJ_BENCH_COMMON_HPP

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <string>
#include <unordered_map>
#include <vector>

#include <cgd/cltj/index/metatrie.hpp>
#include <cgd/cltj/index/compact.hpp>
#include <cgd/cltj/query/iterator.hpp>
#include <cgd/cltj/query/metatrie_iterator.hpp>
#include <cgd/ring/index.hpp>
#include <cgd/ring/unidirectional_index.hpp>
#include <cgd/ltj/algorithm.hpp>
#include <cgd/ltj/traits.hpp>
#include <cgd/ltj/veo/adaptive.hpp>
#include <cgd/ltj/veo/simple.hpp>
#include <cgd/ring/query/iterator.hpp>
#include <cgd/ring/query/unidirectional_iterator.hpp>
#include <cgd/ring/query/adaptive_intersection.hpp>
#include <cgd/ring/query/simple_intersection.hpp>
#include <cgd/ring/query/traits.hpp>
#include <cgd/rdf/types.hpp>
#include <cgd/ltj/results/collector.hpp>
#include <cgd/ltj/triple_pattern.hpp>
#include <cgd/core/file.hpp>
#include <cgd/rdf/parse.hpp>

namespace bench {

using timer = std::chrono::high_resolution_clock;
using query_type = std::vector<cgd::ltj::triple_pattern>;

inline bool is_adaptive_veo(const std::string& veo) {
    return veo == "adaptive";
}

inline bool validate_veo(const std::string& veo) {
    if (veo == "adaptive" || veo == "simple") {
        return true;
    }
    std::cout << "VEO: " << veo << " is not supported." << std::endl;
    return false;
}

inline bool validate_query_veo(const std::string& veo) {
    if (veo == "adaptive" || veo == "simple" || veo == "adaptive-intersection" || veo == "simple-intersection") {
        return true;
    }
    std::cout << "VEO: " << veo << " is not supported." << std::endl;
    return false;
}

inline bool validate_query_type(const std::string& type) {
    if (type == "normal" || type == "star") {
        return true;
    }
    std::cout << "Type of index: " << type << " is not supported." << std::endl;
    return false;
}

inline std::vector<cgd::rdf::triple> load_id_dataset(const std::string& dataset) {
    std::vector<cgd::rdf::triple> triples;
    std::ifstream ifs(dataset);
    uint32_t s, p, o;
    cgd::rdf::triple spo;
    while (ifs >> s >> p >> o) {
        spo[0] = s;
        spo[1] = p;
        spo[2] = o;
        triples.emplace_back(spo);
    }
    return triples;
}

template <class index_type> int build_id_index(const std::string& dataset, const std::string& suffix) {
    std::vector<cgd::rdf::triple> triples = load_id_dataset(dataset);
    std::cout << "D.size()=" << triples.size() << std::endl;
    triples.shrink_to_fit();
    std::cout << "Dataset: " << 3 * triples.size() * sizeof(uint32_t) << " bytes." << std::endl;

    auto start = timer::now();
    index_type index(triples);
    auto stop = timer::now();

    sdsl::store_to_file(index, dataset + suffix);

    std::cout << "Index saved" << std::endl;
    std::cout << std::chrono::duration_cast<std::chrono::seconds>(stop - start).count() << " seconds." << std::endl;
    std::cout << sdsl::memory_monitor::peak() << " bytes." << std::endl;
    return 0;
}

inline int dispatch_build_id(const std::string& dataset, const std::string& index_kind) {
    if (index_kind == "cltj") {
        return build_id_index<cgd::cltj::index>(dataset, ".cltj");
    }
    if (index_kind == "xcltj") {
        return build_id_index<cgd::cltj::metatrie_index>(dataset, ".xcltj");
    }
    if (index_kind == "uncltj") {
        return build_id_index<cgd::cltj::uncompressed_index>(dataset, ".uncltj");
    }
    if (index_kind == "ring") {
        return build_id_index<cgd::ring::index<>>(dataset, ".ring");
    }
    if (index_kind == "c-ring") {
        return build_id_index<cgd::ring::compressed_index>(dataset, ".c-ring");
    }
    if (index_kind == "ring-sel") {
        return build_id_index<cgd::ring::plain_index>(dataset, ".ring-sel");
    }
    if (index_kind == "uring") {
        return build_id_index<cgd::ring::unidirectional_index<>>(dataset, ".uring");
    }
    if (index_kind == "c-uring") {
        return build_id_index<cgd::ring::compressed_unidirectional_index>(dataset, ".c-uring");
    }
    if (index_kind == "b-ring") {
        return build_id_index<cgd::ring::byte_index>(dataset, ".b-ring");
    }
    if (index_kind == "b-uring") {
        return build_id_index<cgd::ring::byte_unidirectional_index>(dataset, ".b-uring");
    }
    if (index_kind == "cb-ring") {
        return build_id_index<cgd::ring::compressed_byte_index>(dataset, ".cb-ring");
    }
    if (index_kind == "cb-uring") {
        return build_id_index<cgd::ring::compressed_byte_unidirectional_index>(dataset, ".cb-uring");
    }
    if (index_kind == "h-ring") {
        return build_id_index<cgd::ring::hybrid_index>(dataset, ".h-ring");
    }
    if (index_kind == "h-uring") {
        return build_id_index<cgd::ring::hybrid_unidirectional_index>(dataset, ".h-uring");
    }
    std::cout << "Index kind: " << index_kind << " is not supported." << std::endl;
    return 1;
}

template <class algorithm_type, class results_type>
inline void run_join(algorithm_type& ltj, results_type& res, uint64_t limit, uint64_t timeout, bool use_join_v2) {
    if (use_join_v2) {
        ltj.join_v2(res, limit, timeout);
    } else {
        ltj.join(res, limit, timeout);
    }
}

template <class algorithm_type, class index_type>
void run_id_query_loop(index_type& graph, const std::vector<std::string>& query_strings, uint64_t limit,
                       uint64_t timeout, bool use_join_v2) {
    typedef ::cgd::ltj::results::collector<typename algorithm_type::tuple_type> results_type;
    uint64_t nQ = 0;
    for (const std::string& query_string : query_strings) {
        std::vector<cgd::ltj::triple_pattern> query = cgd::rdf::ids::get_query(query_string);
        results_type res;

        auto start = timer::now();
        algorithm_type ltj(&query, &graph);
        run_join(ltj, res, limit, timeout, use_join_v2);
        auto stop = timer::now();

        auto time = std::chrono::duration_cast<std::chrono::nanoseconds>(stop - start).count();
        std::cout << nQ << ";" << res.size() << ";" << time << std::endl;
        ++nQ;
    }
}

template <class index_type, template <class, class, class> class iterator_template, class trait_type,
          template <class, class> class veo_template>
void query_id_with_veo(const std::string& file, const std::vector<std::string>& query_strings, uint64_t limit,
                       uint64_t timeout, bool use_join_v2) {
    index_type graph;
    sdsl::load_from_file(graph, file);
    std::cout << "Index loaded: " << sdsl::size_in_bytes(graph) << " bytes." << std::endl;

    typedef iterator_template<index_type, uint8_t, uint64_t> iterator_type;
    typedef cgd::ltj::algorithm<iterator_type, veo_template<iterator_type, trait_type>> algorithm_type;
    run_id_query_loop<algorithm_type>(graph, query_strings, limit, timeout, use_join_v2);
}

template <class index_type, template <class, class, class> class iterator_template, class trait_type>
void dispatch_id_query_veo(const std::string& file, const std::vector<std::string>& query_strings, uint64_t limit,
                           uint64_t timeout, bool use_join_v2, const std::string& veo) {
    if (is_adaptive_veo(veo)) {
        query_id_with_veo<index_type, iterator_template, trait_type, cgd::ltj::veo::adaptive>(file, query_strings, limit,
                                                                                             timeout, use_join_v2);
    } else {
        query_id_with_veo<index_type, iterator_template, trait_type, cgd::ltj::veo::simple>(file, query_strings, limit,
                                                                                           timeout, use_join_v2);
    }
}

template <class index_type, template <class, class, class> class iterator_template, class size_trait_type,
          class intersection_trait_type>
void dispatch_ring_query_veo(const std::string& file, const std::vector<std::string>& query_strings, uint64_t limit,
                             uint64_t timeout, const std::string& veo) {
    if (veo == "adaptive-intersection") {
        query_id_with_veo<index_type, iterator_template, intersection_trait_type, cgd::ring::veo::adaptive_intersection>(
            file, query_strings, limit, timeout, false);
    } else if (veo == "simple-intersection") {
        query_id_with_veo<index_type, iterator_template, intersection_trait_type, cgd::ring::veo::simple_intersection>(
            file, query_strings, limit, timeout, false);
    } else {
        dispatch_id_query_veo<index_type, iterator_template, size_trait_type>(file, query_strings, limit, timeout,
                                                                              false, veo);
    }
}

template <class index_type, template <class, class, class> class iterator_template>
void dispatch_id_query_trait(const std::string& file, const std::vector<std::string>& query_strings, uint64_t limit,
                             uint64_t timeout, bool use_join_v2, const std::string& type, const std::string& veo) {
    if (type == "normal") {
        dispatch_id_query_veo<index_type, iterator_template, cgd::ltj::util::trait_distinct>(file, query_strings, limit,
                                                                                        timeout, use_join_v2, veo);
    } else {
        dispatch_id_query_veo<index_type, iterator_template, cgd::ltj::util::trait_size>(file, query_strings, limit, timeout,
                                                                                    use_join_v2, veo);
    }
}

inline int dispatch_id_query(const std::string& file, const std::string& queries, uint64_t limit,
                             const std::string& index_kind, const std::string& type, uint64_t timeout,
                             const std::string& veo) {
    if (!validate_query_type(type) || !validate_query_veo(veo)) {
        return 1;
    }

    std::vector<std::string> query_strings;
    if (!::cgd::util::file::get_file_content(queries, query_strings)) {
        return 1;
    }

    if (index_kind == "cltj") {
        if (!validate_veo(veo)) {
            return 1;
        }
        dispatch_id_query_trait<cgd::cltj::index, cgd::cltj::iterator>(file, query_strings, limit, timeout, true,
                                                                           type, veo);
    } else if (index_kind == "xcltj") {
        if (!validate_veo(veo)) {
            return 1;
        }
        dispatch_id_query_trait<cgd::cltj::metatrie_index, cgd::cltj::metatrie_iterator>(file, query_strings, limit,
                                                                                        timeout, false, type, veo);
    } else if (index_kind == "uncltj") {
        if (!validate_veo(veo)) {
            return 1;
        }
        dispatch_id_query_trait<cgd::cltj::uncompressed_index, cgd::cltj::iterator>(file, query_strings, limit, timeout, false,
                                                                             type, veo);
    } else if (index_kind == "ring") {
        dispatch_ring_query_veo<cgd::ring::index<>, cgd::ring::iterator, cgd::ring::util::trait_size,
                                cgd::ring::util::trait_intersect<3>>(file, query_strings, limit, timeout, veo);
    } else if (index_kind == "c-ring") {
        dispatch_ring_query_veo<cgd::ring::compressed_index, cgd::ring::iterator, cgd::ring::util::trait_size,
                                cgd::ring::util::trait_intersect<3>>(file, query_strings, limit, timeout, veo);
    } else if (index_kind == "ring-sel") {
        dispatch_ring_query_veo<cgd::ring::plain_index, cgd::ring::iterator, cgd::ring::util::trait_size,
                                cgd::ring::util::trait_intersect<3>>(file, query_strings, limit, timeout, veo);
    } else if (index_kind == "uring") {
        dispatch_ring_query_veo<cgd::ring::unidirectional_index<>, cgd::ring::unidirectional_iterator, cgd::ring::util::trait_size,
                                cgd::ring::util::trait_intersect_unidirectional<3>>(file, query_strings, limit, timeout,
                                                                               veo);
    } else if (index_kind == "c-uring") {
        dispatch_ring_query_veo<cgd::ring::compressed_unidirectional_index, cgd::ring::unidirectional_iterator, cgd::ring::util::trait_size,
                                cgd::ring::util::trait_intersect_unidirectional<3>>(file, query_strings, limit, timeout,
                                                                               veo);
    } else if (index_kind == "b-ring") {
        dispatch_ring_query_veo<cgd::ring::byte_index, cgd::ring::iterator, cgd::ring::util::trait_size,
                                cgd::ring::util::trait_intersect<3>>(file, query_strings, limit, timeout, veo);
    } else if (index_kind == "b-uring") {
        dispatch_ring_query_veo<cgd::ring::byte_unidirectional_index, cgd::ring::unidirectional_iterator, cgd::ring::util::trait_size,
                                cgd::ring::util::trait_intersect_unidirectional<3>>(file, query_strings, limit, timeout,
                                                                               veo);
    } else if (index_kind == "cb-ring") {
        dispatch_ring_query_veo<cgd::ring::compressed_byte_index, cgd::ring::iterator, cgd::ring::util::trait_size,
                                cgd::ring::util::trait_intersect<3>>(file, query_strings, limit, timeout, veo);
    } else if (index_kind == "cb-uring") {
        dispatch_ring_query_veo<cgd::ring::compressed_byte_unidirectional_index, cgd::ring::unidirectional_iterator, cgd::ring::util::trait_size,
                                cgd::ring::util::trait_intersect_unidirectional<3>>(file, query_strings, limit, timeout,
                                                                               veo);
    } else if (index_kind == "h-ring") {
        dispatch_ring_query_veo<cgd::ring::hybrid_index, cgd::ring::iterator, cgd::ring::util::trait_size,
                                cgd::ring::util::trait_intersect<3>>(file, query_strings, limit, timeout, veo);
    } else if (index_kind == "h-uring") {
        dispatch_ring_query_veo<cgd::ring::hybrid_unidirectional_index, cgd::ring::unidirectional_iterator, cgd::ring::util::trait_size,
                                cgd::ring::util::trait_intersect_unidirectional<3>>(file, query_strings, limit, timeout,
                                                                               veo);
    } else {
        std::cout << "Index kind: " << index_kind << " is not supported." << std::endl;
        return 1;
    }
    return 0;
}

} // namespace bench

#endif // CLTJ_BENCH_COMMON_HPP
