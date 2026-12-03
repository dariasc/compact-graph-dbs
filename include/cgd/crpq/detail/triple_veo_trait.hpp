#ifndef CGD_CRPQ_DETAIL_TRIPLE_VEO_TRAIT_HPP
#define CGD_CRPQ_DETAIL_TRIPLE_VEO_TRAIT_HPP

#include <cstdint>
#include <type_traits>
#include <utility>

#include <cgd/ltj/traits.hpp>

namespace cgd::crpq::detail {

template <class Iterator, class = void> struct triple_veo_trait {
    static uint64_t subject(const Iterator& iterator) {
        return iterator.interval_length();
    }

    static uint64_t predicate(const Iterator& iterator) {
        return iterator.interval_length();
    }

    static uint64_t object(const Iterator& iterator) {
        return iterator.interval_length();
    }
};

template <class Iterator>
struct triple_veo_trait<Iterator, std::void_t<decltype(std::declval<Iterator&>().nfixed)>>
    : cgd::ltj::util::trait_size {};

} // namespace cgd::crpq::detail

#endif // CGD_CRPQ_DETAIL_TRIPLE_VEO_TRAIT_HPP
