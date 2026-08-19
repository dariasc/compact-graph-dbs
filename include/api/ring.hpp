#ifndef API_RING_HPP
#define API_RING_HPP

#include <cstdint>

#include <index/ring/ring.hpp>
#include <index/ring/uring.hpp>
#include <query/ltj_algorithm.hpp>
#include <query/ring/ltj_iterator.hpp>
#include <query/ring/ltj_iterator_unidirectional.hpp>
#include <query/ring/veo_adaptive_intersection.hpp>
#include <query/ring/veo_simple_intersection.hpp>
#include <query/ring/veo_traits.hpp>

namespace ring {

template <class Index> using ring_iterator = ltj_iterator<Index, uint8_t, uint64_t>;

template <class Index> using uring_iterator = ltj_iterator_unidirectional<Index, uint8_t, uint64_t>;

template <class Iterator>
using adaptive_algorithm = ltj::ltj_algorithm<Iterator, ltj::veo::veo_adaptive<Iterator, util::trait_size>>;

template <class Index, uint64_t Depth = 3>
using iring_algorithm =
    ltj::ltj_algorithm<ring_iterator<Index>,
                       veo::veo_adaptive_intersection<ring_iterator<Index>, util::trait_intersect<Depth>>>;

template <class Index, uint64_t Depth = 3>
using iring_global_algorithm =
    ltj::ltj_algorithm<ring_iterator<Index>,
                       veo::veo_simple_intersection<ring_iterator<Index>, util::trait_intersect<Depth>>>;

template <class Index, uint64_t Depth = 3>
using iuring_algorithm =
    ltj::ltj_algorithm<uring_iterator<Index>, veo::veo_adaptive_intersection<
                                                  uring_iterator<Index>, util::trait_intersect_unidirectional<Depth>>>;

template <class Index, uint64_t Depth = 3>
using iuring_global_algorithm =
    ltj::ltj_algorithm<uring_iterator<Index>, veo::veo_simple_intersection<
                                                  uring_iterator<Index>, util::trait_intersect_unidirectional<Depth>>>;

} // namespace ring

#endif // API_RING_HPP
