#ifndef CLTJ_BENCH_COMMON_HPP
#define CLTJ_BENCH_COMMON_HPP

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <map>
#include <string>
#include <unordered_map>
#include <vector>

#include <cgd/rdf/dictionary/map.hpp>
#include <cgd/cltj/index/metatrie.hpp>
#include <cgd/cltj/index/dynamic_metatrie.hpp>
#include <cgd/cltj/index/dynamic.hpp>
#include <cgd/cltj/index/compact.hpp>
#include <cgd/cltj/query/dynamic_iterator.hpp>
#include <cgd/cltj/query/dynamic_metatrie_iterator.hpp>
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

struct update_type {
    cgd::rdf::triple triple;
    bool insert;
};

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
    if (index_kind == "cltj-dyn") {
        return build_id_index<cgd::cltj::dynamic_index>(dataset, ".cltj-dyn");
    }
    if (index_kind == "xcltj-dyn") {
        return build_id_index<cgd::cltj::dynamic_metatrie_index>(dataset, ".xcltj-dyn");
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

inline void add_queries(const std::string& from, std::vector<query_type>& queries) {
    std::vector<std::string> str_queries;
    if (::cgd::util::file::get_file_content(from, str_queries)) {
        for (const std::string& q : str_queries) {
            std::unordered_map<std::string, uint8_t> hash_table_vars;
            query_type query;
            std::vector<std::string> tokens_query = cgd::rdf::tokenizer(q, '.');
            for (std::string& token : tokens_query) {
                query.push_back(cgd::rdf::ids::get_triple_pattern(token, hash_table_vars));
            }
            queries.push_back(query);
        }
    }
}

inline void add_updates(const std::string& from, std::vector<update_type>& updates) {
    std::vector<std::string> lines;
    if (::cgd::util::file::get_file_content(from, lines)) {
        for (uint64_t i = 0; i + 1 < lines.size(); i += 2) {
            update_type update;
            update.insert = (lines[i] == "Insert");
            update.triple = cgd::rdf::ids::get_triple(lines[i + 1]);
            updates.push_back(update);
        }
    }
}

template <class index_type>
inline void apply_update(index_type& graph, const update_type& update, uint64_t update_index) {
    auto start = timer::now();
    if (update.insert) {
        graph.insert(update.triple);
    } else {
        graph.remove(update.triple);
    }
    auto stop = timer::now();
    auto time = std::chrono::duration_cast<std::chrono::nanoseconds>(stop - start).count();
    std::cout << (update.insert ? "I" : "D") << ";" << update_index << ";0;" << time << std::endl;
}

template <class algorithm_type, class index_type>
inline void run_update_query(index_type& graph, const query_type& query, uint64_t query_index, uint64_t limit,
                             bool use_join_v2) {
    typedef ::cgd::ltj::results::collector<typename algorithm_type::tuple_type> results_type;
    results_type res;
    auto start = timer::now();
    algorithm_type ltj(&query, &graph);
    run_join(ltj, res, limit, 600, use_join_v2);
    auto stop = timer::now();
    auto time = std::chrono::duration_cast<std::chrono::nanoseconds>(stop - start).count();
    std::cout << "Q;" << query_index << ";" << res.size() << ";" << time << std::endl;
}

template <class index_type, template <class, class, class> class iterator_template, class trait_type,
          template <class, class> class veo_template>
void query_upq(const std::string& index, const std::vector<query_type>& queries,
               const std::vector<update_type>& updates, uint64_t limit, uint64_t upq, bool use_join_v2) {
    typedef iterator_template<index_type, uint8_t, uint64_t> iterator_type;
    typedef cgd::ltj::algorithm<iterator_type, veo_template<iterator_type, trait_type>> algorithm_type;

    index_type graph;
    sdsl::load_from_file(graph, index);
    std::cout << "Index loaded : " << sdsl::size_in_bytes(graph) << " bytes." << std::endl;

    uint64_t i_up = 0;
    uint64_t nQ = 0;
    for (const query_type& q : queries) {
        for (uint64_t i = 0; i < upq && i_up < updates.size(); ++i, ++i_up) {
            apply_update(graph, updates[i_up], i_up);
        }
        run_update_query<algorithm_type>(graph, q, nQ, limit, use_join_v2);
        ++nQ;
    }
}

template <class index_type, template <class, class, class> class iterator_template, class trait_type,
          template <class, class> class veo_template>
void query_qpu(const std::string& index, const std::vector<query_type>& queries,
               const std::vector<update_type>& updates, uint64_t limit, uint64_t qpu, bool use_join_v2) {
    typedef iterator_template<index_type, uint8_t, uint64_t> iterator_type;
    typedef cgd::ltj::algorithm<iterator_type, veo_template<iterator_type, trait_type>> algorithm_type;

    index_type graph;
    sdsl::load_from_file(graph, index);
    std::cout << "Index loaded : " << sdsl::size_in_bytes(graph) << " bytes." << std::endl;

    uint64_t i_up = 0;
    uint64_t nQ = 0;
    for (const query_type& q : queries) {
        run_update_query<algorithm_type>(graph, q, nQ, limit, use_join_v2);
        ++nQ;
        if (qpu != 0 && nQ % qpu == 0 && i_up < updates.size()) {
            apply_update(graph, updates[i_up], i_up);
            ++i_up;
        }
    }
}

template <class index_type, template <class, class, class> class iterator_template, class trait_type,
          template <class, class> class veo_template>
void run_update_workload(const std::string& index, const std::vector<query_type>& queries,
                         const std::vector<update_type>& updates, float ratio, uint64_t limit, bool use_join_v2) {
    if (ratio < 1) {
        uint64_t qpu = static_cast<uint64_t>(std::ceil(1 / ratio));
        std::cout << "Queries per update: " << qpu << std::endl;
        query_qpu<index_type, iterator_template, trait_type, veo_template>(index, queries, updates, limit, qpu,
                                                                           use_join_v2);
    } else {
        uint64_t upq = static_cast<uint64_t>(ratio);
        query_upq<index_type, iterator_template, trait_type, veo_template>(index, queries, updates, limit, upq,
                                                                           use_join_v2);
    }
}

template <class index_type, template <class, class, class> class iterator_template, class trait_type>
void dispatch_update_veo(const std::string& index, const std::vector<query_type>& queries,
                         const std::vector<update_type>& updates, float ratio, uint64_t limit, bool use_join_v2,
                         const std::string& veo) {
    if (is_adaptive_veo(veo)) {
        run_update_workload<index_type, iterator_template, trait_type, cgd::ltj::veo::adaptive>(
            index, queries, updates, ratio, limit, use_join_v2);
    } else {
        run_update_workload<index_type, iterator_template, trait_type, cgd::ltj::veo::simple>(index, queries, updates,
                                                                                             ratio, limit, use_join_v2);
    }
}

template <class index_type, template <class, class, class> class iterator_template>
void dispatch_update_trait(const std::string& index, const std::vector<query_type>& queries,
                           const std::vector<update_type>& updates, float ratio, uint64_t limit, bool use_join_v2,
                           const std::string& type, const std::string& veo) {
    if (type == "normal") {
        dispatch_update_veo<index_type, iterator_template, cgd::ltj::util::trait_distinct>(index, queries, updates, ratio,
                                                                                      limit, use_join_v2, veo);
    } else {
        dispatch_update_veo<index_type, iterator_template, cgd::ltj::util::trait_size>(index, queries, updates, ratio, limit,
                                                                                  use_join_v2, veo);
    }
}

inline int dispatch_update(const std::string& index, const std::string& query_file, const std::string& update_file,
                           float ratio, uint64_t limit, const std::string& index_kind, const std::string& type,
                           const std::string& veo) {
    if (!validate_query_type(type) || !validate_veo(veo)) {
        return 1;
    }

    std::vector<query_type> queries;
    std::vector<update_type> updates;
    add_queries(query_file, queries);
    add_updates(update_file, updates);

    if (index_kind == "cltj-dyn") {
        dispatch_update_trait<cgd::cltj::dynamic_index, cgd::cltj::dynamic_iterator>(index, queries, updates, ratio, limit,
                                                                            false, type, veo);
    } else if (index_kind == "xcltj-dyn") {
        dispatch_update_trait<cgd::cltj::dynamic_metatrie_index, cgd::cltj::dynamic_metatrie_iterator>(
            index, queries, updates, ratio, limit, true, type, veo);
    } else {
        std::cout << "Index kind: " << index_kind << " is not supported." << std::endl;
        return 1;
    }
    return 0;
}

template <class index_type, template <class, class, class> class iterator_template>
void query_indel(const std::string& index, const std::vector<query_type>& queries,
                 const std::vector<update_type>& updates, uint64_t limit) {
    typedef iterator_template<index_type, uint8_t, uint64_t> iterator_type;
    typedef cgd::ltj::algorithm<iterator_type, cgd::ltj::veo::adaptive<iterator_type, cgd::ltj::util::trait_size>>
        algorithm_type;

    index_type graph;
    sdsl::load_from_file(graph, index);
    std::cout << "Index loaded : " << sdsl::size_in_bytes(graph) << " bytes." << std::endl;

    uint64_t i_up = 0;
    uint64_t nQ = 0;
    for (const query_type& q : queries) {
        if (i_up < updates.size()) {
            apply_update(graph, updates[i_up], i_up);
            ++i_up;
        }
        run_update_query<algorithm_type>(graph, q, nQ, limit, false);
        ++nQ;
    }
}

inline int dispatch_indels(const std::string& index, const std::string& query_file, const std::string& update_file,
                           uint64_t limit, const std::string& index_kind) {
    std::vector<query_type> queries;
    std::vector<update_type> updates;
    add_queries(query_file, queries);
    add_updates(update_file, updates);

    if (index_kind == "cltj-dyn") {
        query_indel<cgd::cltj::dynamic_index, cgd::cltj::dynamic_iterator>(index, queries, updates, limit);
    } else if (index_kind == "xcltj-dyn") {
        query_indel<cgd::cltj::dynamic_metatrie_index, cgd::cltj::dynamic_metatrie_iterator>(index, queries, updates, limit);
    } else {
        std::cout << "Index kind: " << index_kind << " is not supported." << std::endl;
        return 1;
    }
    return 0;
}

template <class index_type> int build_rdf_index(const std::string& dataset, const std::string& suffix) {
    std::string index_name = dataset + "." + suffix + ".idx";
    std::string dict_so_name = dataset + "." + suffix + ".so";
    std::string dict_p_name = dataset + "." + suffix + ".p";

    std::ifstream ifs(dataset);
    cgd::rdf::triple spo;
    std::string line;
    std::vector<cgd::rdf::triple> triples;

    auto start = timer::now();
    std::map<std::string, uint64_t> map_so, map_p;
    std::map<std::string, uint64_t>::iterator it;
    uint64_t id_so = 0, id_p = 0;
    while (std::getline(ifs, line)) {
        if (line.empty()) {
            break;
        }
        auto spo_str = cgd::rdf::str::get_triple(line);
        if ((it = map_so.find(spo_str[0])) == map_so.end()) {
            map_so.insert({spo_str[0], ++id_so});
            spo[0] = id_so;
        } else {
            spo[0] = it->second;
        }
        if ((it = map_p.find(spo_str[1])) == map_p.end()) {
            map_p.insert({spo_str[1], ++id_p});
            spo[1] = id_p;
        } else {
            spo[1] = it->second;
        }
        if ((it = map_so.find(spo_str[2])) == map_so.end()) {
            map_so.insert({spo_str[2], ++id_so});
            spo[2] = id_so;
        } else {
            spo[2] = it->second;
        }
        triples.emplace_back(spo);
    }
    auto stop = timer::now();
    std::cout << "Mapping: " << std::chrono::duration_cast<std::chrono::seconds>(stop - start).count() << " seconds."
              << std::endl;
    triples.shrink_to_fit();
    std::cout << "Dataset: " << 3 * triples.size() * sizeof(uint32_t) << " bytes." << std::endl;

    start = timer::now();
    cgd::rdf::dictionary::basic_map dict_so(map_so);
    cgd::rdf::dictionary::basic_map dict_p(map_p);
    stop = timer::now();
    std::cout << "Dictionaries: " << std::chrono::duration_cast<std::chrono::seconds>(stop - start).count()
              << " seconds." << std::endl;

    start = timer::now();
    index_type index(triples);
    stop = timer::now();

    sdsl::store_to_file(index, index_name);
    sdsl::store_to_file(dict_p, dict_p_name);
    sdsl::store_to_file(dict_so, dict_so_name);

    std::cout << "Size index : " << sdsl::size_in_bytes(index) << " (bytes)" << std::endl;
    std::cout << "Size dictP : " << sdsl::size_in_bytes(dict_p) << " (bytes)" << std::endl;
    std::cout << "Size dictSO: " << sdsl::size_in_bytes(dict_so) << " (bytes)" << std::endl;
    std::cout << "Index saved" << std::endl;
    std::cout << std::chrono::duration_cast<std::chrono::seconds>(stop - start).count() << " seconds." << std::endl;
    return 0;
}

inline int dispatch_rdf_build(const std::string& dataset, const std::string& index_kind) {
    if (index_kind == "cltj") {
        return build_rdf_index<cgd::cltj::dynamic_index>(dataset, "cltj");
    }
    if (index_kind == "xcltj") {
        return build_rdf_index<cgd::cltj::dynamic_metatrie_index>(dataset, "xcltj");
    }
    std::cout << "Index kind: " << index_kind << " is not supported." << std::endl;
    return 1;
}

template <class algorithm_type, class index_type>
void run_rdf_query_loop(index_type& graph, cgd::rdf::dictionary::basic_map& dict_so, cgd::rdf::dictionary::basic_map& dict_p,
                        const std::vector<std::string>& query_strings, uint64_t limit) {
    typedef ::cgd::ltj::results::collector<typename algorithm_type::tuple_type> results_type;
    uint64_t nQ = 0;
    for (const std::string& query_string : query_strings) {
        results_type res;
        std::vector<std::vector<std::string>> res_str;
        std::unordered_map<std::string, uint8_t> hash_table_vars;
        std::vector<bool> vars_in_p;
        std::vector<cgd::ltj::triple_pattern> query;

        auto t0 = timer::now();
        std::vector<cgd::rdf::string_triple> tokens = cgd::rdf::str::get_query(query_string);
        for (cgd::rdf::string_triple& token : tokens) {
            auto p = cgd::rdf::str::get_triple_pattern(token, hash_table_vars, vars_in_p, dict_so, dict_p);
            query.push_back(p.second);
        }
        auto t1 = timer::now();
        algorithm_type ltj(&query, &graph);
        ltj.join(res, limit, 600);
        auto t2 = timer::now();

        std::vector<std::string> tmp_str(hash_table_vars.size());
        uint64_t l = std::min(static_cast<uint64_t>(results_type::buckets), static_cast<uint64_t>(res.size()));
        res_str.reserve(l);
        for (uint64_t i = 0; i < l; ++i) {
            const auto& tuple = res[i];
            for (uint64_t j = 0; j < tuple.size(); ++j) {
                auto id = tuple[j].first;
                tmp_str[id] = vars_in_p[id] ? dict_p.extract(tuple[j].second) : dict_so.extract(tuple[j].second);
            }
            res_str.push_back(tmp_str);
        }
        auto t3 = timer::now();
        auto str_to_id = std::chrono::duration_cast<std::chrono::nanoseconds>(t1 - t0).count();
        auto run = std::chrono::duration_cast<std::chrono::nanoseconds>(t2 - t1).count();
        auto id_to_str = std::chrono::duration_cast<std::chrono::nanoseconds>(t3 - t2).count();
        auto total = std::chrono::duration_cast<std::chrono::nanoseconds>(t3 - t0).count();
        std::cout << nQ << ";" << res.size() << ";" << str_to_id << ";" << run << ";" << id_to_str << ";" << total
                  << std::endl;
        ++nQ;
        dict_so.reset_cache();
        dict_p.reset_cache();
    }
}

template <class index_type, template <class, class, class> class iterator_template, class trait_type,
          template <class, class> class veo_template>
void query_rdf_with_veo(const std::string& dataset, const std::string& suffix,
                        const std::vector<std::string>& query_strings, uint64_t limit) {
    index_type graph;
    cgd::rdf::dictionary::basic_map dict_so;
    cgd::rdf::dictionary::basic_map dict_p;

    sdsl::load_from_file(graph, dataset + "." + suffix + ".idx");
    std::cout << "Index loaded : " << sdsl::size_in_bytes(graph) << " bytes." << std::endl;
    sdsl::load_from_file(dict_so, dataset + "." + suffix + ".so");
    std::cout << "DictSO loaded: " << sdsl::size_in_bytes(dict_so) << " bytes." << std::endl;
    sdsl::load_from_file(dict_p, dataset + "." + suffix + ".p");
    std::cout << "DictP loaded : " << sdsl::size_in_bytes(dict_p) << " bytes." << std::endl;

    typedef iterator_template<index_type, uint8_t, uint64_t> iterator_type;
    typedef cgd::ltj::algorithm<iterator_type, veo_template<iterator_type, trait_type>> algorithm_type;
    run_rdf_query_loop<algorithm_type>(graph, dict_so, dict_p, query_strings, limit);
}

template <class index_type, template <class, class, class> class iterator_template, class trait_type>
void dispatch_rdf_query_veo(const std::string& dataset, const std::string& suffix,
                            const std::vector<std::string>& query_strings, uint64_t limit, const std::string& veo) {
    if (is_adaptive_veo(veo)) {
        query_rdf_with_veo<index_type, iterator_template, trait_type, cgd::ltj::veo::adaptive>(dataset, suffix,
                                                                                              query_strings, limit);
    } else {
        query_rdf_with_veo<index_type, iterator_template, trait_type, cgd::ltj::veo::simple>(dataset, suffix,
                                                                                            query_strings, limit);
    }
}

template <class index_type, template <class, class, class> class iterator_template>
void dispatch_rdf_query_trait(const std::string& dataset, const std::string& suffix,
                              const std::vector<std::string>& query_strings, uint64_t limit, const std::string& type,
                              const std::string& veo) {
    if (type == "normal") {
        dispatch_rdf_query_veo<index_type, iterator_template, cgd::ltj::util::trait_distinct>(dataset, suffix, query_strings,
                                                                                         limit, veo);
    } else {
        dispatch_rdf_query_veo<index_type, iterator_template, cgd::ltj::util::trait_size>(dataset, suffix, query_strings,
                                                                                     limit, veo);
    }
}

inline int dispatch_rdf_query(const std::string& dataset, const std::string& queries, uint64_t limit,
                              const std::string& index_kind, const std::string& type, const std::string& veo) {
    if (!validate_query_type(type) || !validate_veo(veo)) {
        return 1;
    }
    std::vector<std::string> query_strings;
    if (!::cgd::util::file::get_file_content(queries, query_strings)) {
        return 1;
    }

    if (index_kind == "cltj") {
        dispatch_rdf_query_trait<cgd::cltj::dynamic_index, cgd::cltj::dynamic_iterator>(dataset, "cltj", query_strings, limit,
                                                                               type, veo);
    } else if (index_kind == "xcltj") {
        dispatch_rdf_query_trait<cgd::cltj::dynamic_metatrie_index, cgd::cltj::dynamic_metatrie_iterator>(
            dataset, "xcltj", query_strings, limit, type, veo);
    } else {
        std::cout << "Index kind: " << index_kind << " is not supported." << std::endl;
        return 1;
    }
    return 0;
}

} // namespace bench

#endif // CLTJ_BENCH_COMMON_HPP
