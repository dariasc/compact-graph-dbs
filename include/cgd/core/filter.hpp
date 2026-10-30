#ifndef CGD_CORE_FILTER_HPP
#define CGD_CORE_FILTER_HPP

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <memory>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

#include <mum.h>
#include <binfuse/filter.hpp>
#include <cgd/rdf/types.hpp>

namespace cgd {

namespace detail {

// Fast, deterministic 64-bit MUM-hash for pairs of arbitrary 64-bit IDs
inline uint64_t hash_pair(uint64_t a, uint64_t b) noexcept {
    const uint64_t buf[2] = {a, b};
    return mum_hash(buf, sizeof(buf), 0);
}

// Fast, deterministic 64-bit MUM-hash for ground triples of arbitrary 64-bit IDs
inline uint64_t hash_triple(uint64_t s, uint64_t p, uint64_t o) noexcept {
    const uint64_t buf[3] = {s, p, o};
    return mum_hash(buf, sizeof(buf), 0);
}

struct empty_filter {
    inline bool contains2(uint64_t, uint64_t) const noexcept { return true; }
    inline bool contains3(uint64_t, uint64_t, uint64_t) const noexcept { return true; }
    inline bool is_predicate_covered(uint64_t) const noexcept { return false; }
    std::size_t size_bytes() const noexcept { return 0; }
    bool empty() const noexcept { return true; }
    void build_from_keys(std::vector<uint64_t>&) {}
    bool save(const std::string&) const { return true; }
    bool load(const std::string&) { return true; }
    void set_covered_predicates(const std::vector<uint64_t>&) {}
};

} // namespace detail

// Compact, high-performance Binary Fuse Filter (binfuse) wrapper
template <class BinfuseFilter = binfuse::filter8>
class membership_filter {
  public:
    using filter_backend_type = BinfuseFilter;

  private:
    std::unique_ptr<BinfuseFilter> m_filter;
    std::vector<char> m_buffer;
    std::vector<bool> m_covered_pids;

  public:
    membership_filter() = default;
    membership_filter(membership_filter&& o) noexcept
        : m_filter(std::move(o.m_filter)), m_buffer(std::move(o.m_buffer)),
          m_covered_pids(std::move(o.m_covered_pids)) {}
    membership_filter& operator=(membership_filter&& o) noexcept {
        if (this != &o) {
            m_filter = std::move(o.m_filter);
            m_buffer = std::move(o.m_buffer);
            m_covered_pids = std::move(o.m_covered_pids);
        }
        return *this;
    }
    membership_filter(const membership_filter&) = delete;
    membership_filter& operator=(const membership_filter&) = delete;
    ~membership_filter() = default;

    void set_covered_predicates(const std::vector<uint64_t>& pids) {
        if (pids.empty()) {
            m_covered_pids.clear();
            return;
        }
        uint64_t max_pid = *std::max_element(pids.begin(), pids.end());
        m_covered_pids.assign(max_pid + 1, false);
        for (uint64_t p : pids) {
            m_covered_pids[p] = true;
        }
    }

    inline bool is_predicate_covered(uint64_t pid) const noexcept {
        if (m_covered_pids.empty()) return true;
        return pid < m_covered_pids.size() && m_covered_pids[pid];
    }

    inline bool empty() const noexcept {
        return !m_filter || !m_filter->is_populated();
    }

    inline bool contains2(uint64_t a, uint64_t b) const noexcept {
        if (empty()) return true;
        const uint64_t key = detail::hash_pair(a, b);
        return m_filter->contains(key);
    }

    inline bool contains3(uint64_t a, uint64_t b, uint64_t c) const noexcept {
        if (empty()) return true;
        const uint64_t key = detail::hash_triple(a, b, c);
        return m_filter->contains(key);
    }

    void build_from_keys(std::vector<uint64_t>& keys) {
        if (keys.empty()) {
            m_filter.reset();
            m_buffer.clear();
            return;
        }
        std::sort(keys.begin(), keys.end());
        keys.erase(std::unique(keys.begin(), keys.end()), keys.end());
        m_filter = std::make_unique<BinfuseFilter>(keys);
    }

    bool save(const std::string& path) const {
        std::ofstream out(path, std::ios::binary);
        if (!out) return false;
        if (empty()) {
            uint64_t zero = 0;
            out.write(reinterpret_cast<const char*>(&zero), sizeof(zero));
            return true;
        }
        uint64_t bytes = m_filter->serialization_bytes();
        out.write(reinterpret_cast<const char*>(&bytes), sizeof(bytes));
        std::vector<char> buf(bytes);
        m_filter->serialize(buf.data());
        out.write(buf.data(), bytes);
        return true;
    }

    bool load(const std::string& path) {
        std::ifstream in(path, std::ios::binary);
        if (!in) return false;
        uint64_t bytes = 0;
        in.read(reinterpret_cast<char*>(&bytes), sizeof(bytes));
        if (bytes == 0) {
            m_filter.reset();
            m_buffer.clear();
            return true;
        }
        m_buffer.resize(bytes);
        in.read(m_buffer.data(), bytes);
        m_filter = std::make_unique<BinfuseFilter>();
        m_filter->deserialize(m_buffer.data());
        return true;
    }

    template <typename PairContainer>
    void build_pairs(const PairContainer& pairs) {
        std::vector<uint64_t> keys;
        keys.reserve(pairs.size());
        for (const auto& [a, b] : pairs) {
            keys.push_back(detail::hash_pair(a, b));
        }
        build_from_keys(keys);
    }

    void build_pairs(std::initializer_list<std::pair<uint64_t, uint64_t>> pairs) {
        build_pairs<std::initializer_list<std::pair<uint64_t, uint64_t>>>(pairs);
    }

    template <typename TripleContainer>
    void build_triples(const TripleContainer& triples) {
        std::vector<uint64_t> keys;
        keys.reserve(triples.size());
        for (const auto& t : triples) {
            keys.push_back(detail::hash_triple(t[0], t[1], t[2]));
        }
        build_from_keys(keys);
    }

    void build_triples(std::initializer_list<std::array<uint64_t, 3>> triples) {
        build_triples<std::initializer_list<std::array<uint64_t, 3>>>(triples);
    }

    std::size_t size_bytes() const noexcept {
        if (empty()) return 0;
        return m_filter->serialization_bytes();
    }
};

using membership_filter8  = membership_filter<binfuse::filter8>;
using membership_filter16 = membership_filter<binfuse::filter16>;

// Filter configuration policy specifying which projection orders to instantiate
template <bool HasSP = true, bool HasPO = true, bool HasSO = false, bool HasSPO = false>
struct filter_configuration {
    static constexpr bool has_sp  = HasSP;
    static constexpr bool has_po  = HasPO;
    static constexpr bool has_so  = HasSO;
    static constexpr bool has_spo = HasSPO;
};

using sp_po_filters    = filter_configuration<true, true, false, false>;
using sp_filters       = filter_configuration<true, false, false, false>;
using po_filters       = filter_configuration<false, true, false, false>;
using all_four_filters = filter_configuration<true, true, true, true>;
using no_filters       = filter_configuration<false, false, false, false>;

// Compile-time trait detection
template <class Index, class = void>
struct has_sp_filter : std::false_type {};
template <class Index>
struct has_sp_filter<Index, std::void_t<decltype(std::declval<const Index&>().filter_sp())>> {
    static constexpr bool value = !std::is_same_v<std::decay_t<decltype(std::declval<const Index&>().filter_sp())>, detail::empty_filter>;
};
template <class Index>
inline constexpr bool has_sp_filter_v = has_sp_filter<Index>::value;

template <class Index, class = void>
struct has_po_filter : std::false_type {};
template <class Index>
struct has_po_filter<Index, std::void_t<decltype(std::declval<const Index&>().filter_po())>> {
    static constexpr bool value = !std::is_same_v<std::decay_t<decltype(std::declval<const Index&>().filter_po())>, detail::empty_filter>;
};
template <class Index>
inline constexpr bool has_po_filter_v = has_po_filter<Index>::value;

template <class Index, class = void>
struct has_so_filter : std::false_type {};
template <class Index>
struct has_so_filter<Index, std::void_t<decltype(std::declval<const Index&>().filter_so())>> {
    static constexpr bool value = !std::is_same_v<std::decay_t<decltype(std::declval<const Index&>().filter_so())>, detail::empty_filter>;
};
template <class Index>
inline constexpr bool has_so_filter_v = has_so_filter<Index>::value;

template <class Index, class = void>
struct has_spo_filter : std::false_type {};
template <class Index>
struct has_spo_filter<Index, std::void_t<decltype(std::declval<const Index&>().filter_spo())>> {
    static constexpr bool value = !std::is_same_v<std::decay_t<decltype(std::declval<const Index&>().filter_spo())>, detail::empty_filter>;
};
template <class Index>
inline constexpr bool has_spo_filter_v = has_spo_filter<Index>::value;

// Filter-Augmented Index Decorator
template <class Index, class Config = sp_po_filters>
class filtered_index : public Index {
  public:
    using base_type = Index;
    using config_type = Config;

  private:
    using sp_type  = std::conditional_t<Config::has_sp,  membership_filter8, detail::empty_filter>;
    using po_type  = std::conditional_t<Config::has_po,  membership_filter8, detail::empty_filter>;
    using so_type  = std::conditional_t<Config::has_so,  membership_filter8, detail::empty_filter>;
    using spo_type = std::conditional_t<Config::has_spo, membership_filter8, detail::empty_filter>;

    sp_type  m_filter_sp;
    po_type  m_filter_po;
    so_type  m_filter_so;
    spo_type m_filter_spo;

  public:
    filtered_index() = default;
    filtered_index(filtered_index&&) noexcept = default;
    filtered_index& operator=(filtered_index&&) noexcept = default;

    explicit filtered_index(Index&& base) : Index(std::move(base)) {}

    template <class... Args>
    explicit filtered_index(std::vector<cgd::rdf::triple>& triples, Args&&... args)
        : Index(triples, std::forward<Args>(args)...) {
        build_filters(triples);
    }

    template <class... Args>
    explicit filtered_index(const std::vector<cgd::rdf::triple>& triples, Args&&... args)
        : Index(triples, std::forward<Args>(args)...) {
        build_filters(triples);
    }

    void build_filters(const std::vector<cgd::rdf::triple>& triples) {
        if constexpr (Config::has_sp) {
            std::vector<uint64_t> keys;
            keys.reserve(triples.size());
            for (const auto& t : triples) {
                keys.push_back(detail::hash_pair(t[0], t[1]));
            }
            m_filter_sp.build_from_keys(keys);
        }
        if constexpr (Config::has_po) {
            std::vector<uint64_t> keys;
            keys.reserve(triples.size());
            for (const auto& t : triples) {
                keys.push_back(detail::hash_pair(t[1], t[2]));
            }
            m_filter_po.build_from_keys(keys);
        }
        if constexpr (Config::has_so) {
            std::vector<uint64_t> keys;
            keys.reserve(triples.size());
            for (const auto& t : triples) {
                keys.push_back(detail::hash_pair(t[0], t[2]));
            }
            m_filter_so.build_from_keys(keys);
        }
        if constexpr (Config::has_spo) {
            std::vector<uint64_t> keys;
            keys.reserve(triples.size());
            for (const auto& t : triples) {
                keys.push_back(detail::hash_triple(t[0], t[1], t[2]));
            }
            m_filter_spo.build_from_keys(keys);
        }
    }

    const sp_type&  filter_sp()  const noexcept { return m_filter_sp; }
    const po_type&  filter_po()  const noexcept { return m_filter_po; }
    const so_type&  filter_so()  const noexcept { return m_filter_so; }
    const spo_type& filter_spo() const noexcept { return m_filter_spo; }

    sp_type&  filter_sp()  noexcept { return m_filter_sp; }
    po_type&  filter_po()  noexcept { return m_filter_po; }
    so_type&  filter_so()  noexcept { return m_filter_so; }
    spo_type& filter_spo() noexcept { return m_filter_spo; }

    void set_covered_predicates(const std::vector<uint64_t>& pids) {
        if constexpr (Config::has_sp)  m_filter_sp.set_covered_predicates(pids);
        if constexpr (Config::has_po)  m_filter_po.set_covered_predicates(pids);
        if constexpr (Config::has_so)  m_filter_so.set_covered_predicates(pids);
        if constexpr (Config::has_spo) m_filter_spo.set_covered_predicates(pids);
    }

    std::size_t filter_footprint_bytes() const noexcept {
        return m_filter_sp.size_bytes() + m_filter_po.size_bytes() +
               m_filter_so.size_bytes() + m_filter_spo.size_bytes();
    }
};

} // namespace cgd

#endif // CGD_CORE_FILTER_HPP
