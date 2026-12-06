#ifndef CGD_LTJ_PREDICTOR_HPP
#define CGD_LTJ_PREDICTOR_HPP

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <type_traits>
#include <utility>
#include <vector>

namespace cgd::ltj {

template <class Trait> struct scalar_min_predictor {
    template <class VarType, class Iterator, class Index>
    static uint64_t estimate(VarType var, const std::vector<Iterator*>& iterators, Index*) {
        uint64_t min_w = std::numeric_limits<uint64_t>::max();
        for (Iterator* iter : iterators) {
            uint64_t w = 0;
            if (iter->is_variable_subject(var)) {
                w = Trait::subject(*iter);
            } else if (iter->is_variable_predicate(var)) {
                w = Trait::predicate(*iter);
            } else {
                w = Trait::object(*iter);
            }
            if (w < min_w) {
                min_w = w;
            }
        }
        return min_w;
    }
};

template <class Trait> struct intersection_predictor {
    template <class VarType, class Iterator, class Index>
    static uint64_t estimate(VarType var, const std::vector<Iterator*>& iterators, Index* index) {
        std::vector<uint64_t> partition_weights;
        for (Iterator* iter : iterators) {
            std::vector<uint64_t> candidate;
            if (iter->is_variable_subject(var)) {
                candidate = Trait::subject(index, *iter);
            } else if (iter->is_variable_predicate(var)) {
                candidate = Trait::predicate(index, *iter);
            } else {
                candidate = Trait::object(index, *iter);
            }
            if (partition_weights.empty()) {
                partition_weights = std::move(candidate);
            } else {
                const std::size_t partitions = std::min(partition_weights.size(), candidate.size());
                for (std::size_t i = 0; i < partitions; ++i) {
                    partition_weights[i] = std::min(partition_weights[i], candidate[i]);
                }
            }
        }
        uint64_t sum = 0;
        for (const uint64_t w : partition_weights) {
            sum += w;
        }
        return sum;
    }
};

namespace detail {

template <class P, class VarType, class Iterator, class Index>
concept is_predictor = requires(VarType var, const std::vector<Iterator*>& iterators, Index* index) {
    { P::estimate(var, iterators, index) } -> std::convertible_to<uint64_t>;
};

template <class PredictorOrTrait, class VarType, class Iterator, class Index>
using resolve_predictor_t =
    std::conditional_t<is_predictor<PredictorOrTrait, VarType, Iterator, Index>, PredictorOrTrait,
                       scalar_min_predictor<PredictorOrTrait>>;

} // namespace detail

} // namespace cgd::ltj

#endif // CGD_LTJ_PREDICTOR_HPP
