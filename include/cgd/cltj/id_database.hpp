#ifndef CGD_CLTJ_ID_DATABASE_HPP
#define CGD_CLTJ_ID_DATABASE_HPP

#include <cgd/cltj/index/metatrie.hpp>
#include <cgd/cltj/index/dynamic_metatrie.hpp>
#include <cgd/cltj/index/dynamic.hpp>
#include <cgd/cltj/index/compact.hpp>
#include <cgd/cltj/query/dynamic_iterator.hpp>
#include <cgd/cltj/query/dynamic_metatrie_iterator.hpp>
#include <cgd/cltj/query/iterator.hpp>
#include <cgd/cltj/query/metatrie_iterator.hpp>
#include <cgd/ltj/algorithm.hpp>
#include <cgd/ltj/veo/adaptive.hpp>
#include <cgd/ltj/veo/simple.hpp>
#include <cgd/rdf/types.hpp>
#include <cgd/rdf/parse.hpp>

namespace cgd::cltj {

template <class Index = cgd::cltj::dynamic_index, class Trait = cgd::ltj::util::trait_size,
          class Iterator = cgd::cltj::dynamic_iterator<Index, uint8_t, uint64_t>,
          class Veo = cgd::ltj::veo::adaptive<Iterator, Trait>>
class id_database {
  public:
    typedef uint64_t size_type;
    typedef uint32_t value_type;
    typedef Index index_type;
    typedef Trait trait_type;
    typedef uint8_t var_type;
    typedef uint64_t const_type;
    typedef Iterator iterator_type;
    typedef Veo veo_type;
    typedef cgd::ltj::algorithm<iterator_type, veo_type> algorithm_type;
    typedef typename algorithm_type::tuple_type tuple_type;

  private:
    index_type m_index;

    void build(const std::string& dataset) {
        std::vector<cgd::rdf::triple> D;
        uint64_t id_so = 0, id_p = 0;
        std::ifstream ifs(dataset);
        std::cout << "============================================================" << std::endl;
        std::cout << "Reading data... " << std::flush;
        // 1. Read data
        uint32_t s, p, o;
        cgd::rdf::triple spo;
        auto start = std::chrono::high_resolution_clock::now();
        do {
            ifs >> s >> p >> o;
            if (ifs.fail())
                break;
            spo[0] = s;
            spo[1] = p;
            spo[2] = o;
            D.emplace_back(spo);
        } while (!ifs.eof());
        D.shrink_to_fit();
        auto stop = std::chrono::high_resolution_clock::now();
        auto secs = std::chrono::duration_cast<std::chrono::seconds>(stop - start).count();
        std::cout << "done. [" << secs << " secs. ]" << std::endl;

        size_type size_data = 3 * D.size() * sizeof(::uint32_t);

        // 2. Build index
        std::cout << "Building index... " << std::flush;
        start = std::chrono::high_resolution_clock::now();
        m_index = index_type(D);
        stop = std::chrono::high_resolution_clock::now();
        secs = std::chrono::duration_cast<std::chrono::seconds>(stop - start).count();
        std::cout << "done. [" << secs << " secs. ]" << std::endl;

        size_type size_index = sdsl::size_in_bytes(m_index);

        std::cout << std::endl;
        std::cout << "============================================================" << std::endl;
        std::cout << "Index    : " << size_index << " bytes. " << std::endl;
        std::cout << "Bin. data: " << size_data << " bytes. " << std::endl;
        std::cout << "Ratio    : " << (size_index) / (double)size_data * 100 << "%" << std::endl;
        std::cout << "============================================================" << std::endl;
    }

  public:
    id_database() = default;

    explicit id_database(const std::string& dataset) {
        build(dataset);
    }

    template <class result_type>
    bool query(const std::string& query_str, result_type& res, size_type limit = 1000,
               size_type timeout_seconds = 600) {
        std::vector<cgd::ltj::triple_pattern> query = cgd::rdf::ids::get_query(query_str);
        algorithm_type ltj(&query, &m_index);
        ltj.join(res, limit, timeout_seconds);
        return true;
    }

    bool insert(const std::string& triple) {
        auto spo = cgd::rdf::ids::get_triple(triple);
        return m_index.insert(spo);
    }

    bool remove(const std::string& triple) {
        auto spo = cgd::rdf::ids::get_triple(triple);
        return m_index.remove(spo);
    }

    void swap(id_database& o) {
        std::swap(m_index, o.m_index);
    }

    size_type serialize(std::ostream& out, sdsl::structure_tree_node* v = nullptr, std::string name = "") const {
        sdsl::structure_tree_node* child = sdsl::structure_tree::add_child(v, name, sdsl::util::class_name(*this));
        size_type written_bytes = 0;
        written_bytes += m_index.serialize(out, child, "index");
        sdsl::structure_tree::add_size(child, written_bytes);
        return written_bytes;
    }

    void load(std::istream& in) {
        m_index.load(in);
    }
};

// Full Tries + Dynamic + VEO adaptive
typedef cgd::cltj::id_database<> dynamic_id_database;
// Full Tries + Dynamic + VEO global
typedef cgd::cltj::id_database<cgd::cltj::dynamic_index, cgd::ltj::util::trait_size,
                       cgd::cltj::dynamic_iterator<cgd::cltj::dynamic_index, uint8_t, uint64_t>,
                       cgd::ltj::veo::simple<cgd::cltj::dynamic_iterator<cgd::cltj::dynamic_index, uint8_t, uint64_t>>>
    dynamic_id_database_global;
// Meta Tries + Dynamic + VEO adaptive
typedef cgd::cltj::id_database<cgd::cltj::dynamic_metatrie_index, cgd::ltj::util::trait_size,
                       cgd::cltj::dynamic_metatrie_iterator<cgd::cltj::dynamic_metatrie_index, uint8_t, uint64_t>>
    dynamic_metatrie_id_database;
// Meta Tries + Dynamic + VEO global
typedef cgd::cltj::id_database<
    cgd::cltj::dynamic_metatrie_index, cgd::ltj::util::trait_size,
    cgd::cltj::dynamic_metatrie_iterator<cgd::cltj::dynamic_metatrie_index, uint8_t, uint64_t>,
    cgd::ltj::veo::simple<cgd::cltj::dynamic_metatrie_iterator<cgd::cltj::dynamic_metatrie_index, uint8_t, uint64_t>>>
    dynamic_metatrie_id_database_global;

// Full Tries + Static + VEO adaptive
typedef cgd::cltj::id_database<cgd::cltj::index> static_id_database;
// Full Tries + Static + VEO global
typedef cgd::cltj::id_database<cgd::cltj::index, cgd::ltj::util::trait_size,
                       cgd::cltj::iterator<cgd::cltj::index, uint8_t, uint64_t>,
                       cgd::ltj::veo::simple<cgd::cltj::iterator<cgd::cltj::index, uint8_t, uint64_t>>>
    id_database_global;
// Meta Tries + Static + VEO adaptive
typedef cgd::cltj::id_database<cgd::cltj::metatrie_index, cgd::ltj::util::trait_size,
                       cgd::cltj::metatrie_iterator<cgd::cltj::metatrie_index, uint8_t, uint64_t>>
    metatrie_id_database;
// Meta Tries + Static + VEO global
typedef cgd::cltj::id_database<cgd::cltj::metatrie_index, cgd::ltj::util::trait_size,
                       cgd::cltj::metatrie_iterator<cgd::cltj::metatrie_index, uint8_t, uint64_t>,
                       cgd::ltj::veo::simple<cgd::cltj::metatrie_iterator<cgd::cltj::metatrie_index, uint8_t, uint64_t>>>
    metatrie_id_database_global;

} // namespace cltj
#endif // CGD_CLTJ_ID_DATABASE_HPP
