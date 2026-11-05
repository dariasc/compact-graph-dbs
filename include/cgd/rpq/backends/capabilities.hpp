#ifndef CGD_RPQ_BACKENDS_CAPABILITIES_HPP
#define CGD_RPQ_BACKENDS_CAPABILITIES_HPP

#include <stdexcept>
#include <type_traits>

#include <cgd/ring/index.hpp>
#include <cgd/ring/unidirectional_index.hpp>
#include <cgd/rpq/evaluation.hpp>

namespace cgd::rpq {
namespace detail {

template <class T, class = void>
struct is_multiary_bwt : std::false_type {};

template <class T>
struct is_multiary_bwt<T, std::void_t<decltype(T::is_multiary)>> : std::integral_constant<bool, T::is_multiary> {};

template <class Index> struct supports_wavelet_evaluation : std::false_type {};

template <class bwt_so_t, class bwt_p_t>
struct supports_wavelet_evaluation<cgd::ring::index<bwt_so_t, bwt_p_t>>
    : std::integral_constant<bool, !is_multiary_bwt<bwt_so_t>::value && !is_multiary_bwt<bwt_p_t>::value> {};

template <class bwt_t>
struct supports_wavelet_evaluation<cgd::ring::unidirectional_index<bwt_t>>
    : std::integral_constant<bool, !is_multiary_bwt<bwt_t>::value> {};

template <class Index> inline constexpr bool supports_wavelet_evaluation_v = supports_wavelet_evaluation<Index>::value;

template <class Index> struct supports_batched_evaluation : std::false_type {};

template <class bwt_t>
struct supports_batched_evaluation<cgd::ring::unidirectional_index<bwt_t>>
    : std::integral_constant<bool, !is_multiary_bwt<bwt_t>::value> {};

template <class Index> inline constexpr bool supports_batched_evaluation_v = supports_batched_evaluation<Index>::value;

template <class Index> void validate_evaluation(evaluation strategy) {
    if (strategy == evaluation::nodewise) {
        return;
    }
    if constexpr (!supports_wavelet_evaluation_v<Index>) {
        throw std::invalid_argument("wavelet RPQ evaluation requires a Ring-family index");
    } else {
        if (strategy == evaluation::selective) {
            return;
        }
        if (strategy == evaluation::batched) {
            if constexpr (supports_batched_evaluation_v<Index>) {
                return;
            }
            throw std::invalid_argument("batched RPQ evaluation requires a uRing index");
        }
        throw std::invalid_argument("invalid RPQ evaluation mode");
    }
}

} // namespace detail
} // namespace cgd::rpq

#endif // CGD_RPQ_BACKENDS_CAPABILITIES_HPP
