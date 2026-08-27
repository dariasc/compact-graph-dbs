#ifndef QUERY_RPQ_INDEX_TRAITS_HPP
#define QUERY_RPQ_INDEX_TRAITS_HPP

#include <type_traits>

#include <index/ring/ring.hpp>
#include <index/ring/uring.hpp>

namespace rpq {
namespace detail {

template <class Index> struct supports_wavelet : std::false_type {};

template <class bwt_so_t, class bwt_p_t> struct supports_wavelet<ring::ring<bwt_so_t, bwt_p_t>> : std::true_type {};

template <class bwt_t> struct supports_wavelet<ring::uring<bwt_t>> : std::true_type {};

template <class Index> inline constexpr bool supports_wavelet_v = supports_wavelet<Index>::value;

} // namespace detail
} // namespace rpq

#endif // QUERY_RPQ_INDEX_TRAITS_HPP
