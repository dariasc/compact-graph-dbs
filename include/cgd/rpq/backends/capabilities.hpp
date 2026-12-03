#ifndef CGD_RPQ_BACKENDS_CAPABILITIES_HPP
#define CGD_RPQ_BACKENDS_CAPABILITIES_HPP

#include <type_traits>

#include <cgd/ring/index.hpp>
#include <cgd/ring/unidirectional_index.hpp>

namespace cgd::rpq {
namespace detail {

template <class Index> struct supports_wavelet_evaluation : std::false_type {};

template <class bwt_so_t, class bwt_p_t> struct supports_wavelet_evaluation<cgd::ring::index<bwt_so_t, bwt_p_t>> : std::true_type {};

template <class bwt_t> struct supports_wavelet_evaluation<cgd::ring::unidirectional_index<bwt_t>> : std::true_type {};

template <class Index> inline constexpr bool supports_wavelet_evaluation_v = supports_wavelet_evaluation<Index>::value;

} // namespace detail
} // namespace rpq

#endif // CGD_RPQ_BACKENDS_CAPABILITIES_HPP
