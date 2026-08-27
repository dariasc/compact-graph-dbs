#ifndef CGD_CLTJ_RDF_DATABASE_HPP
#define CGD_CLTJ_RDF_DATABASE_HPP

#include <cgd/cltj/index/dynamic_metatrie.hpp>
#include <cgd/cltj/index/dynamic.hpp>
#include <cgd/cltj/query/dynamic_iterator.hpp>
#include <cgd/cltj/query/dynamic_metatrie_iterator.hpp>
#include <cgd/ltj/algorithm.hpp>
#include <cgd/ltj/veo/adaptive.hpp>
#include <cgd/ltj/veo/simple.hpp>
#include <cgd/rdf/dictionary/map.hpp>
#include <cgd/rdf/parse.hpp>
#include <cgd/rdf/types.hpp>

namespace cgd::cltj {

template <class Index = cgd::cltj::dynamic_index, class Trait = cgd::ltj::util::trait_size,
          class Iterator = cgd::cltj::dynamic_iterator<Index, uint8_t, uint64_t>,
          class Veo = cgd::ltj::veo::adaptive<Iterator, Trait>>
class rdf_database {
  public:
    typedef uint64_t size_type;
    typedef uint32_t value_type;
    typedef cgd::rdf::dictionary::basic_map dict_type;
    typedef Index index_type;
    typedef Trait trait_type;
    typedef Iterator iterator_type;
    typedef Veo veo_type;
    typedef cgd::ltj::algorithm<iterator_type, veo_type> algorithm_type;
    typedef typename algorithm_type::tuple_str_type tuple_type;

  private:
    dict_type m_dict_so;
    dict_type m_dict_p;
    index_type m_index;

    void build(const std::string& dataset) {
        std::vector<cgd::rdf::triple> D;
        std::map<std::string, uint64_t> map_so, map_p;
        std::map<std::string, uint64_t>::iterator it;
        uint64_t id_so = 0, id_p = 0;
        std::ifstream ifs(dataset);
        cgd::rdf::triple spo;
        std::string line;

        std::cout << "============================================================" << std::endl;
        std::cout << "Reading data and mapping... " << std::flush;
        // 1. Read data and map symbols for bulk construction
        auto start = std::chrono::high_resolution_clock::now();
        do {
            std::getline(ifs, line);
            if (line.empty())
                break;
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
            D.emplace_back(spo);
        } while (!ifs.eof());
        D.shrink_to_fit();
        auto stop = std::chrono::high_resolution_clock::now();
        auto secs = std::chrono::duration_cast<std::chrono::seconds>(stop - start).count();
        std::cout << "done. [" << secs << " secs. ]" << std::endl;

        size_type size_data = 3 * D.size() * sizeof(::uint32_t);

        // 2. Build dictionaries
        std::cout << "Building dictionaries... " << std::flush;
        start = std::chrono::high_resolution_clock::now();
        m_dict_so = cgd::rdf::dictionary::basic_map(map_so);
        m_dict_p = cgd::rdf::dictionary::basic_map(map_p);
        stop = std::chrono::high_resolution_clock::now();
        secs = std::chrono::duration_cast<std::chrono::seconds>(stop - start).count();
        std::cout << "done. [" << secs << " secs. ]" << std::endl;

        // 3. Build index
        std::cout << "Building index... " << std::flush;
        start = std::chrono::high_resolution_clock::now();
        m_index = index_type(D);
        stop = std::chrono::high_resolution_clock::now();
        secs = std::chrono::duration_cast<std::chrono::seconds>(stop - start).count();
        std::cout << "done. [" << secs << " secs. ]" << std::endl;

        size_type size_dict_so = sdsl::size_in_bytes(m_dict_so);
        size_type size_dict_p = sdsl::size_in_bytes(m_dict_p);
        size_type size_index = sdsl::size_in_bytes(m_index);

        std::cout << std::endl;
        std::cout << "============================================================" << std::endl;
        std::cout << "Dict. SO : " << size_dict_so << " bytes. " << std::endl;
        std::cout << "Dict. P  : " << size_dict_p << " bytes. " << std::endl;
        std::cout << "Index    : " << size_index << " bytes. " << std::endl;
        std::cout << "Bin. data: " << size_data << " bytes. " << std::endl;
        std::cout << "Ratio    : " << (size_index) / (double)size_data * 100 << "%" << std::endl;
        std::cout << "============================================================" << std::endl;
    }

  public:
    rdf_database() = default;

    explicit rdf_database(const std::string& dataset) {
        build(dataset);
    }

    template <class result_type>
    bool query(const std::string& query_str, result_type& res, size_type limit = 1000,
               size_type timeout_seconds = 600) {
        cgd::rdf::ht_var_id_type ht_var_id;
        std::vector<bool> var_in_p;
        std::vector<cgd::ltj::triple_pattern> query;

        std::vector<cgd::rdf::string_triple> tokens = cgd::rdf::str::get_query(query_str);
        for (cgd::rdf::string_triple& token : tokens) {
            auto p = cgd::rdf::str::get_triple_pattern(token, ht_var_id, var_in_p, m_dict_so, m_dict_p);
            if (!p.first)
                return false;
            query.push_back(p.second);
        }

        algorithm_type ltj(&query, &m_index);
        ltj.join_str(res, var_in_p, m_dict_so, m_dict_p, limit, timeout_seconds);

        m_dict_p.reset_cache(); // TODO: evaluate cache reset performance
        m_dict_so.reset_cache();
        return true;
    }

    bool insert(const std::string& triple) {
        auto spo_str = cgd::rdf::str::get_triple(triple);
        cgd::rdf::triple spo;
        spo[0] = m_dict_so.get_or_insert(spo_str[0]);
        spo[1] = m_dict_p.get_or_insert(spo_str[1]);
        spo[2] = m_dict_so.get_or_insert(spo_str[2]);
        return m_index.insert(spo);
    }

    bool remove(const std::string& triple) {
        auto spo_str = cgd::rdf::str::get_triple(triple);
        cgd::rdf::triple spo;
        spo[0] = m_dict_so.locate(spo_str[0]);
        if (!spo[0])
            return false;
        spo[1] = m_dict_p.locate(spo_str[1]);
        if (!spo[1])
            return false;
        spo[2] = m_dict_so.get_or_insert(spo_str[2]);
        if (!spo[2])
            return false;
        auto r = m_index.remove_and_report(spo);
        if (r.removed) {
            if (r.rem_in_dict[0])
                m_dict_so.eliminate(spo[0]);
            if (r.rem_in_dict[1])
                m_dict_p.eliminate(spo[1]);
            if (r.rem_in_dict[2])
                m_dict_so.eliminate(spo[2]);
            return true;
        }
        return false;
    }

    void swap(rdf_database& o) {
        std::swap(m_dict_so, o.m_dict_so);
        std::swap(m_dict_p, o.m_dict_p);
        std::swap(m_index, o.m_index);
    }

    size_type serialize(std::ostream& out, sdsl::structure_tree_node* v = nullptr, std::string name = "") const {
        sdsl::structure_tree_node* child = sdsl::structure_tree::add_child(v, name, sdsl::util::class_name(*this));
        size_type written_bytes = 0;
        written_bytes += m_dict_so.serialize(out, child, "dict_so");
        written_bytes += m_dict_p.serialize(out, child, "dict_p");
        written_bytes += m_index.serialize(out, child, "index");
        sdsl::structure_tree::add_size(child, written_bytes);
        return written_bytes;
    }

    void load(std::istream& in) {
        m_dict_so.load(in);
        m_dict_p.load(in);
        m_index.load(in);
    }
};

// Full Tries + Dynamic + VEO adaptive
typedef cgd::cltj::rdf_database<> dynamic_rdf_database;
// Full Tries + Dynamic + VEO global
typedef cgd::cltj::rdf_database<cgd::cltj::dynamic_index, cgd::ltj::util::trait_size,
                       cgd::cltj::dynamic_iterator<cgd::cltj::dynamic_index, uint8_t, uint64_t>,
                       cgd::ltj::veo::simple<cgd::cltj::dynamic_iterator<cgd::cltj::dynamic_index, uint8_t, uint64_t>>>
    dynamic_rdf_database_global;
// Meta Tries + Dynamic + VEO adaptive
typedef cgd::cltj::rdf_database<cgd::cltj::dynamic_metatrie_index, cgd::ltj::util::trait_size,
                       cgd::cltj::dynamic_metatrie_iterator<cgd::cltj::dynamic_metatrie_index, uint8_t, uint64_t>>
    dynamic_metatrie_rdf_database;
// Meta Tries + Dynamic + VEO global
typedef cgd::cltj::rdf_database<
    cgd::cltj::dynamic_metatrie_index, cgd::ltj::util::trait_size,
    cgd::cltj::dynamic_metatrie_iterator<cgd::cltj::dynamic_metatrie_index, uint8_t, uint64_t>,
    cgd::ltj::veo::simple<cgd::cltj::dynamic_metatrie_iterator<cgd::cltj::dynamic_metatrie_index, uint8_t, uint64_t>>>
    dynamic_metatrie_rdf_database_global;

} // namespace cltj
#endif // CGD_CLTJ_RDF_DATABASE_HPP
