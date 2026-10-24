#ifndef CGD_CORE_FILTER_HPP
#define CGD_CORE_FILTER_HPP

#include <cstddef>
#include <cstdint>
#include <type_traits>
#include <utility>
#include <vector>

#include <cgd/rdf/types.hpp>

namespace cgd {

namespace detail {

// Fast 64-bit mixer functions
inline uint64_t hash_2(uint64_t a, uint64_t b, uint64_t seed) noexcept {
    uint64_t h = (a ^ (b << 21) ^ (b >> 43)) ^ seed;
    h ^= h >> 33;
    h *= 0xff51afd7ed558ccdULL;
    h ^= h >> 33;
    h *= 0xc4ceb9fe1a85ec53ULL;
    h ^= h >> 33;
    return h;
}

inline uint64_t hash_3(uint64_t a, uint64_t b, uint64_t c, uint64_t seed) noexcept {
    uint64_t h = (a ^ (b << 20) ^ (c << 40)) ^ seed;
    h ^= h >> 33;
    h *= 0xff51afd7ed558ccdULL;
    h ^= h >> 33;
    h *= 0xc4ceb9fe1a85ec53ULL;
    h ^= h >> 33;
    return h;
}

struct empty_filter {
    inline bool contains2(uint64_t, uint64_t) const noexcept { return true; }
    inline bool contains3(uint64_t, uint64_t, uint64_t) const noexcept { return true; }
    std::size_t size_bytes() const noexcept { return 0; }
};

} // namespace detail

// Compact, high-throughput 3-hash membership filter with power-of-2 bit masking
class membership_filter {
  private:
    std::vector<uint64_t> m_bits;
    uint64_t m_mask = 0;

  public:
    membership_filter() = default;

    explicit membership_filter(std::size_t expected_elements, double bits_per_element = 10.0) {
        init(expected_elements, bits_per_element);
    }

    void init(std::size_t expected_elements, double bits_per_element = 10.0) {
        if (expected_elements == 0) {
            m_bits.clear();
            m_mask = 0;
            return;
        }
        std::size_t target_bits = static_cast<std::size_t>(expected_elements * bits_per_element);
        std::size_t num_bits = 64;
        while (num_bits < target_bits) {
            num_bits <<= 1;
        }
        m_mask = num_bits - 1;
        m_bits.assign(num_bits / 64, 0);
    }

    void insert2(uint64_t a, uint64_t b) noexcept {
        if (m_bits.empty()) return;
        const uint64_t h1 = detail::hash_2(a, b, 0x12345678ULL) & m_mask;
        const uint64_t h2 = detail::hash_2(a, b, 0x87654321ULL) & m_mask;
        const uint64_t h3 = detail::hash_2(a, b, 0xdeadbeefULL) & m_mask;
        m_bits[h1 >> 6] |= (1ULL << (h1 & 63));
        m_bits[h2 >> 6] |= (1ULL << (h2 & 63));
        m_bits[h3 >> 6] |= (1ULL << (h3 & 63));
    }

    inline bool contains2(uint64_t a, uint64_t b) const noexcept {
        if (m_bits.empty()) return true;
        const uint64_t h1 = detail::hash_2(a, b, 0x12345678ULL) & m_mask;
        if ((m_bits[h1 >> 6] & (1ULL << (h1 & 63))) == 0) return false;
        const uint64_t h2 = detail::hash_2(a, b, 0x87654321ULL) & m_mask;
        if ((m_bits[h2 >> 6] & (1ULL << (h2 & 63))) == 0) return false;
        const uint64_t h3 = detail::hash_2(a, b, 0xdeadbeefULL) & m_mask;
        return (m_bits[h3 >> 6] & (1ULL << (h3 & 63))) != 0;
    }

    void insert3(uint64_t a, uint64_t b, uint64_t c) noexcept {
        if (m_bits.empty()) return;
        const uint64_t h1 = detail::hash_3(a, b, c, 0x12345678ULL) & m_mask;
        const uint64_t h2 = detail::hash_3(a, b, c, 0x87654321ULL) & m_mask;
        const uint64_t h3 = detail::hash_3(a, b, c, 0xdeadbeefULL) & m_mask;
        m_bits[h1 >> 6] |= (1ULL << (h1 & 63));
        m_bits[h2 >> 6] |= (1ULL << (h2 & 63));
        m_bits[h3 >> 6] |= (1ULL << (h3 & 63));
    }

    inline bool contains3(uint64_t a, uint64_t b, uint64_t c) const noexcept {
        if (m_bits.empty()) return true;
        const uint64_t h1 = detail::hash_3(a, b, c, 0x12345678ULL) & m_mask;
        if ((m_bits[h1 >> 6] & (1ULL << (h1 & 63))) == 0) return false;
        const uint64_t h2 = detail::hash_3(a, b, c, 0x87654321ULL) & m_mask;
        if ((m_bits[h2 >> 6] & (1ULL << (h2 & 63))) == 0) return false;
        const uint64_t h3 = detail::hash_3(a, b, c, 0xdeadbeefULL) & m_mask;
        return (m_bits[h3 >> 6] & (1ULL << (h3 & 63))) != 0;
    }

    std::size_t size_bytes() const noexcept {
        return m_bits.size() * sizeof(uint64_t);
    }

    bool empty() const noexcept {
        return m_bits.empty();
    }
};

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
    using sp_type  = std::conditional_t<Config::has_sp,  membership_filter, detail::empty_filter>;
    using po_type  = std::conditional_t<Config::has_po,  membership_filter, detail::empty_filter>;
    using so_type  = std::conditional_t<Config::has_so,  membership_filter, detail::empty_filter>;
    using spo_type = std::conditional_t<Config::has_spo, membership_filter, detail::empty_filter>;

    sp_type  m_filter_sp;
    po_type  m_filter_po;
    so_type  m_filter_so;
    spo_type m_filter_spo;

  public:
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
            m_filter_sp.init(triples.size());
            for (const auto& t : triples) {
                m_filter_sp.insert2(t[0], t[1]);
            }
        }
        if constexpr (Config::has_po) {
            m_filter_po.init(triples.size());
            for (const auto& t : triples) {
                m_filter_po.insert2(t[1], t[2]);
            }
        }
        if constexpr (Config::has_so) {
            m_filter_so.init(triples.size());
            for (const auto& t : triples) {
                m_filter_so.insert2(t[0], t[2]);
            }
        }
        if constexpr (Config::has_spo) {
            m_filter_spo.init(triples.size());
            for (const auto& t : triples) {
                m_filter_spo.insert3(t[0], t[1], t[2]);
            }
        }
    }

    const auto& filter_sp()  const noexcept { return m_filter_sp; }
    const auto& filter_po()  const noexcept { return m_filter_po; }
    const auto& filter_so()  const noexcept { return m_filter_so; }
    const auto& filter_spo() const noexcept { return m_filter_spo; }

    std::size_t filter_footprint_bytes() const noexcept {
        return m_filter_sp.size_bytes() + m_filter_po.size_bytes() +
               m_filter_so.size_bytes() + m_filter_spo.size_bytes();
    }
};

} // namespace cgd

#endif // CGD_CORE_FILTER_HPP
