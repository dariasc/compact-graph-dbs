#ifndef CGD_RING_HPP
#define CGD_RING_HPP

#include <cstdint>

#include <cgd/ring/index.hpp>
#include <cgd/ring/unidirectional_index.hpp>
#include <cgd/ltj/algorithm.hpp>
#include <cgd/ltj/predictor.hpp>
#include <cgd/ltj/veo/adaptive.hpp>
#include <cgd/ltj/veo/simple.hpp>
#include <cgd/ring/query/iterator.hpp>
#include <cgd/ring/query/unidirectional_iterator.hpp>
#include <cgd/ring/query/traits.hpp>

namespace cgd::ring {

namespace veo {

template <class Iterator, class Trait = util::trait_intersect<3>>
using adaptive_intersection = cgd::ltj::veo::adaptive<Iterator, cgd::ltj::intersection_predictor<Trait>>;

template <class Iterator, class Trait = util::trait_intersect<3>>
using simple_intersection = cgd::ltj::veo::simple<Iterator, cgd::ltj::intersection_predictor<Trait>>;

} // namespace veo

template <class Index> using ring_iterator = iterator<Index, uint8_t, uint64_t>;

template <class Index> using uring_iterator = unidirectional_iterator<Index, uint8_t, uint64_t>;

template <class Iterator>
using adaptive_algorithm = cgd::ltj::algorithm<Iterator, cgd::ltj::veo::adaptive<Iterator, util::trait_size>>;

template <class Index, uint64_t Depth = 3>
using iring_algorithm =
    cgd::ltj::algorithm<ring_iterator<Index>,
                       veo::adaptive_intersection<ring_iterator<Index>, util::trait_intersect<Depth>>>;

template <class Index, uint64_t Depth = 3>
using iring_global_algorithm =
    cgd::ltj::algorithm<ring_iterator<Index>,
                       veo::simple_intersection<ring_iterator<Index>, util::trait_intersect<Depth>>>;

template <class Index, uint64_t Depth = 3>
using iuring_algorithm =
    cgd::ltj::algorithm<uring_iterator<Index>, veo::adaptive_intersection<
                                                  uring_iterator<Index>, util::trait_intersect_unidirectional<Depth>>>;

template <class Index, uint64_t Depth = 3>
using iuring_global_algorithm =
    cgd::ltj::algorithm<uring_iterator<Index>, veo::simple_intersection<
                                                  uring_iterator<Index>, util::trait_intersect_unidirectional<Depth>>>;

} // namespace cgd::ring

#endif // CGD_RING_HPP
