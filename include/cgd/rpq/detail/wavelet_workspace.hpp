#ifndef CGD_RPQ_DETAIL_WAVELET_WORKSPACE_HPP
#define CGD_RPQ_DETAIL_WAVELET_WORKSPACE_HPP

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>

#include <absl/container/flat_hash_map.h>

#include <cgd/rpq/automaton.hpp>

namespace cgd::rpq {
namespace detail {

struct predicate_mask_tree {
    std::vector<uint64_t> masks;

    predicate_mask_tree() = default;

    predicate_mask_tree(uint32_t tree_level, const cgd::rpq::automaton& automaton, bool inverse)
        : masks(std::size_t{1} << (tree_level + 1U), 0) {
        for (const auto& label : automaton.labels()) {
            if (label.inverse != inverse) {
                continue;
            }
            const auto mask = automaton.graph_label_mask(label.graph_predicate, inverse);
            uint64_t position = 1;
            insert(position, mask);
            for (uint32_t depth = 0; depth < tree_level; ++depth) {
                const auto bit = (label.graph_predicate >> (tree_level - depth - 1)) & 1U;
                position = (position << 1U) | bit;
                insert(position, mask);
            }
        }
    }

    void insert(uint64_t key, uint64_t mask) {
        masks[static_cast<std::size_t>(key)] |= mask;
    }

    uint64_t mask(uint64_t key) const {
        return masks[static_cast<std::size_t>(key)];
    }
};

struct visited_mask_tree {
    uint32_t level = 0;
    uint64_t leaf_base = 0;
    uint64_t max_node = 0;
    absl::flat_hash_map<uint64_t, uint64_t> masks;

    visited_mask_tree() = default;

    visited_mask_tree(uint32_t tree_level, uint64_t maximum_node)
        : level(tree_level), leaf_base(uint64_t{1} << level), max_node(maximum_node) {}

    bool present(uint64_t position) const {
        const auto depth = static_cast<uint32_t>(63U - __builtin_clzll(position));
        if (depth > level) {
            return false;
        }
        const auto depth_base = uint64_t{1} << depth;
        const auto remaining = level - depth;
        const auto prefix = position - depth_base;
        const auto first = prefix << remaining;
        const auto last = ((prefix + 1) << remaining) - 1;
        return last >= 1 && first <= max_node;
    }

    void reset() {
        masks.clear();
    }

    uint64_t mask(uint64_t position) const {
        const auto entry = masks.find(position);
        return entry == masks.end() ? 0 : entry->second;
    }

    uint64_t node_mask(uint64_t node) const {
        return mask(leaf_base + node);
    }

    void mark(uint64_t node, uint64_t states) {
        auto position = leaf_base + node;
        auto value = node_mask(node) | states;
        masks[position] = value;

        while (position > 1) {
            const auto sibling = position ^ 1U;
            if (present(sibling)) {
                value &= mask(sibling);
            }
            position >>= 1U;
            auto entry = masks.find(position);
            if ((entry == masks.end() ? 0 : entry->second) == value) {
                break;
            }
            if (entry == masks.end()) {
                masks.emplace(position, value);
            } else {
                entry->second = value;
            }
        }
    }

    bool covered(uint32_t source_level, uint64_t position, uint64_t states) const {
        if (states == 0) {
            return false;
        }
        const auto depth = static_cast<uint32_t>(63U - __builtin_clzll(position));
        if (source_level > level && depth < (source_level - level)) {
            const auto prefix = position - (uint64_t{1} << depth);
            if (prefix != 0) {
                return false;
            }
            return (mask(1) & states) == states;
        }
        const auto prefix = position - (uint64_t{1} << depth);
        const auto normalized_depth = level - source_level + depth;
        const auto normalized_position = (uint64_t{1} << normalized_depth) | prefix;
        return (mask(normalized_position) & states) == states;
    }

    void prefetch(uint32_t source_level, uint64_t position) const {
        const auto depth = static_cast<uint32_t>(63U - __builtin_clzll(position));
        if (source_level > level && depth < (source_level - level)) {
            masks.prefetch(1);
            return;
        }
        const auto prefix = position - (uint64_t{1} << depth);
        const auto normalized_depth = level - source_level + depth;
        const auto normalized_position = (uint64_t{1} << normalized_depth) | prefix;
        masks.prefetch(normalized_position);
    }
};

struct wavelet_workspace {
    absl::flat_hash_map<uint64_t, uint64_t> pending;
    std::vector<uint64_t> pending_nodes;
    predicate_mask_tree forward_predicates;
    predicate_mask_tree inverse_predicates;
    visited_mask_tree visited_targets;

    wavelet_workspace(uint32_t predicate_level, const cgd::rpq::automaton& automaton, uint64_t max_node,
                      uint64_t node_upper_bound, bool build_predicate_masks = true)
        : forward_predicates(build_predicate_masks ? predicate_mask_tree(predicate_level, automaton, false)
                                                   : predicate_mask_tree{}),
          inverse_predicates(build_predicate_masks ? predicate_mask_tree(predicate_level, automaton, true)
                                                   : predicate_mask_tree{}),
          visited_targets(max_node == 0 ? 0 : static_cast<uint32_t>(64U - __builtin_clzll(max_node)), max_node) {
        const auto reserved_nodes = std::min<uint64_t>(node_upper_bound, 4096);
        pending_nodes.reserve(static_cast<std::size_t>(reserved_nodes));
    }

    void reset() {
        pending.clear();
        pending_nodes.clear();
        visited_targets.reset();
    }

    void mark_seen(uint64_t node, uint64_t states) {
        visited_targets.mark(node, states);
    }

    uint64_t seen(uint64_t node) const {
        return visited_targets.node_mask(node);
    }

    void merge_pending(uint64_t node, uint64_t states) {
        auto& pending_states = pending[node];
        if (pending_states == 0) {
            pending_nodes.push_back(node);
        }
        pending_states |= states;
    }

    bool predicate_allowed(uint64_t position, uint64_t states, bool inverse) const {
        return ((inverse ? inverse_predicates : forward_predicates).mask(position) & states) != 0;
    }

    bool target_allowed(uint32_t level, uint64_t position, uint64_t states) const {
        return !visited_targets.covered(level, position, states);
    }

    void prefetch_target(uint32_t level, uint64_t position) const {
        visited_targets.prefetch(level, position);
    }
};

} // namespace detail
} // namespace rpq

#endif // CGD_RPQ_DETAIL_WAVELET_WORKSPACE_HPP
