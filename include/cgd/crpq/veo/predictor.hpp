#ifndef CGD_CRPQ_VEO_PREDICTOR_HPP
#define CGD_CRPQ_VEO_PREDICTOR_HPP

#include <algorithm>
#include <concepts>
#include <cstdint>
#include <limits>
#include <type_traits>
#include <utility>
#include <vector>

#include <cgd/ring/query/traits.hpp>

namespace cgd::crpq::veo {

struct scalar_min_predictor {
    template <class VarType, class Cursors, class CursorIds, class Index>
    static uint64_t estimate(VarType v, Cursors& cursors, const CursorIds& cursor_ids, Index*) {
        uint64_t min_w = std::numeric_limits<uint64_t>::max();
        for (const auto id : cursor_ids) {
            const uint64_t w = cursors[id].weight(v);
            if (w < min_w) {
                min_w = w;
            }
        }
        return min_w;
    }
};

namespace detail {

template <class TripleIterator, uint64_t Depth = 3>
struct select_iring_trait {
    using type = std::conditional_t<
        requires(const TripleIterator& it) { it.consts(); },
        cgd::ring::util::trait_intersect<Depth>,
        cgd::ring::util::trait_intersect_unidirectional<Depth>>;
};

template <class Index, class Iterator>
concept supports_approx_intersect = requires(Index* idx, const Iterator& it) {
    { it.interval() };
    { idx->ai_bwd_S(uint64_t{1}, it.interval()) } -> std::same_as<std::vector<uint64_t>>;
};

} // namespace detail

template <class Index, class TripleIterator, uint64_t Depth = 3>
struct intersection_predictor {
    using trait_type = typename detail::select_iring_trait<TripleIterator, Depth>::type;

    template <class VarType, class Cursors, class CursorIds>
    static uint64_t estimate(VarType v, Cursors& cursors, const CursorIds& cursor_ids, Index* index) {
        std::vector<uint64_t> partition_weights;
        bool has_partition_weights = false;
        uint64_t fallback_min_w = std::numeric_limits<uint64_t>::max();

        for (const auto id : cursor_ids) {
            auto& cursor = cursors[id];
            bool handled_by_iring = false;

            if constexpr (detail::supports_approx_intersect<Index, TripleIterator>) {
                if (index && cursor.is_triple()) {
                    const auto* tc = cursor.as_triple();
                    const auto& tpat = tc->pattern();
                    const auto& iter = tc->iterator();

                    std::vector<uint64_t> weights;
                    if (tpat.s_is_variable() && tpat.term_s.value == v) {
                        weights = trait_type::subject(index, iter);
                        handled_by_iring = true;
                    } else if (tpat.p_is_variable() && tpat.term_p.value == v) {
                        weights = trait_type::predicate(index, iter);
                        handled_by_iring = true;
                    } else if (tpat.o_is_variable() && tpat.term_o.value == v) {
                        weights = trait_type::object(index, iter);
                        handled_by_iring = true;
                    }

                    if (handled_by_iring) {
                        if (!has_partition_weights) {
                            partition_weights = std::move(weights);
                            has_partition_weights = true;
                        } else {
                            const uint64_t partitions = std::min(partition_weights.size(), weights.size());
                            for (uint64_t i = 0; i < partitions; ++i) {
                                partition_weights[i] = std::min(partition_weights[i], weights[i]);
                            }
                        }
                    }
                }
            }

            if (!handled_by_iring) {
                fallback_min_w = std::min(fallback_min_w, cursor.weight(v));
            }
        }

        if (has_partition_weights) {
            uint64_t final_weight = 0;
            for (const uint64_t w : partition_weights) {
                final_weight += w;
            }
            if (fallback_min_w != std::numeric_limits<uint64_t>::max()) {
                final_weight = std::min(final_weight, fallback_min_w);
            }
            return final_weight;
        }
        return (fallback_min_w == std::numeric_limits<uint64_t>::max()) ? 0 : fallback_min_w;
    }
};

} // namespace cgd::crpq::veo

#endif // CGD_CRPQ_VEO_PREDICTOR_HPP
