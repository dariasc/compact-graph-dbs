#ifndef QUERY_RPQ_DETAIL_RPQ_ALGORITHM_STATE_HPP
#define QUERY_RPQ_DETAIL_RPQ_ALGORITHM_STATE_HPP

#include <cstdint>
#include <functional>
#include <utility>

namespace rpq {
namespace detail {

struct product_state {
    uint64_t node;
    uint64_t automaton_states;
};

struct node_batch {
    uint64_t first_node;
    uint64_t last_node;
    uint64_t automaton_states;
};

struct pair_hash {
    std::size_t operator()(const std::pair<uint64_t, uint64_t>& value) const {
        return std::hash<uint64_t>{}(value.first) ^ (std::hash<uint64_t>{}(value.second) << 1U);
    }
};

} // namespace detail
} // namespace rpq

#endif // QUERY_RPQ_DETAIL_RPQ_ALGORITHM_STATE_HPP
