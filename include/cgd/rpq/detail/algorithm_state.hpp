#ifndef CGD_RPQ_DETAIL_ALGORITHM_STATE_HPP
#define CGD_RPQ_DETAIL_ALGORITHM_STATE_HPP

#include <cstdint>
#include <functional>
#include <utility>

#include <cgd/rpq/evaluation.hpp>

namespace cgd::rpq {
namespace detail {

using traversal_direction = cgd::rpq::direction;
enum class predicate_direction { forward, inverse };
enum class edge_direction { outgoing, incoming };
enum class selective_ring_expansion { disabled, enabled };

struct product_state {
    uint64_t node;
    uint64_t automaton_states;
};

struct node_batch {
    uint64_t first_node;
    uint64_t last_node;
    uint64_t automaton_states;
};


} // namespace detail
} // namespace cgd::rpq

#endif // CGD_RPQ_DETAIL_ALGORITHM_STATE_HPP
