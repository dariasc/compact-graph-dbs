#ifndef CGD_RING_QUERY_TRAITS_HPP
#define CGD_RING_QUERY_TRAITS_HPP

#include <cstdint>
#include <vector>

#include <cgd/rdf/types.hpp>

namespace cgd::ring {
namespace util {

// Ring represents the current trie prefix as a BWT interval. Its length is
// the available cardinality estimate used by the shared adaptive VEO.
struct trait_size {
    template <class Iterator> static uint64_t subject(const Iterator& iter) {
        return iter.interval_length();
    }

    template <class Iterator> static uint64_t predicate(const Iterator& iter) {
        return iter.interval_length();
    }

    template <class Iterator> static uint64_t object(const Iterator& iter) {
        return iter.interval_length();
    }
};

// Estimates an intersection by partitioning the wavelet-tree alphabet at a
// fixed depth. Each returned value is the size of one alphabet partition.
template <uint64_t Depth = 3> struct trait_intersect {
    template <class Index, class Iterator>
    static std::vector<uint64_t> get(Index* index, const Iterator& iter, cgd::rdf::state_type component) {
        if (component == cgd::rdf::s) {
            return subject(index, iter);
        }
        if (component == cgd::rdf::p) {
            return predicate(index, iter);
        }
        return object(index, iter);
    }

    template <class Index, class Iterator> static std::vector<uint64_t> subject(Index* index, const Iterator& iter) {
        if (iter.level() == 1 && iter.state()[0] == cgd::rdf::o) {
            return index->ai_fwd_S(Depth, iter.consts()[0]);
        }
        return index->ai_bwd_S(Depth, iter.interval());
    }

    template <class Index, class Iterator> static std::vector<uint64_t> predicate(Index* index, const Iterator& iter) {
        if (iter.level() == 1 && iter.state()[0] == cgd::rdf::s) {
            return index->ai_fwd_P(Depth, iter.consts()[0]);
        }
        return index->ai_bwd_P(Depth, iter.interval());
    }

    template <class Index, class Iterator> static std::vector<uint64_t> object(Index* index, const Iterator& iter) {
        if (iter.level() == 1 && iter.state()[0] == cgd::rdf::p) {
            return index->ai_fwd_O(Depth, iter.consts()[0]);
        }
        return index->ai_bwd_O(Depth, iter.interval());
    }
};

// URing stores both cyclic directions, so its forward estimates use the
// current interval rather than the bound constant used by Ring.
template <uint64_t Depth = 3> struct trait_intersect_unidirectional {
    template <class Index, class Iterator>
    static std::vector<uint64_t> get(Index* index, const Iterator& iter, cgd::rdf::state_type component) {
        if (component == cgd::rdf::s) {
            return subject(index, iter);
        }
        if (component == cgd::rdf::p) {
            return predicate(index, iter);
        }
        return object(index, iter);
    }

    template <class Index, class Iterator> static std::vector<uint64_t> subject(Index* index, const Iterator& iter) {
        if (iter.level() == 1 && iter.state()[0] == cgd::rdf::o) {
            return index->ai_fwd_S(Depth, iter.interval());
        }
        return index->ai_bwd_S(Depth, iter.interval());
    }

    template <class Index, class Iterator> static std::vector<uint64_t> predicate(Index* index, const Iterator& iter) {
        if (iter.level() == 1 && iter.state()[0] == cgd::rdf::s) {
            return index->ai_fwd_P(Depth, iter.interval());
        }
        return index->ai_bwd_P(Depth, iter.interval());
    }

    template <class Index, class Iterator> static std::vector<uint64_t> object(Index* index, const Iterator& iter) {
        if (iter.level() == 1 && iter.state()[0] == cgd::rdf::p) {
            return index->ai_fwd_O(Depth, iter.interval());
        }
        return index->ai_bwd_O(Depth, iter.interval());
    }
};

} // namespace util
} // namespace ring

#endif // CGD_RING_QUERY_TRAITS_HPP
