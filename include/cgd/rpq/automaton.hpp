#ifndef CGD_RPQ_AUTOMATON_HPP
#define CGD_RPQ_AUTOMATON_HPP

#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>
#include <absl/container/inlined_vector.h>

namespace cgd::rpq {

class automaton {
  public:
    using state_type = uint64_t;
    using predicate_type = uint64_t;
    using predicate_map_type = std::unordered_map<std::string, predicate_type>;

    struct label_type {
        predicate_type graph_predicate = 0;
        predicate_type automaton_predicate = 0;
        bool inverse = false;
    };

    enum class expression_kind { generic, single_label, alternatives, two_label_path };

  private:
    class impl;
    std::unique_ptr<impl> m_impl;

  public:
    automaton(const std::string& expression, const predicate_map_type& predicates, std::size_t predicate_count = 0);
    ~automaton();

    automaton(automaton&&) noexcept;
    automaton& operator=(automaton&&) noexcept;

    automaton(const automaton&) = delete;
    automaton& operator=(const automaton&) = delete;

    bool valid() const;
    state_type initial_states() const;
    state_type final_states() const;
    state_type next_forward(state_type states, predicate_type automaton_predicate) const;
    state_type next_backward(state_type states, predicate_type automaton_predicate) const;
    state_type next_forward_graph(state_type states, predicate_type graph_predicate, bool inverse) const;
    state_type next_backward_graph(state_type states, predicate_type graph_predicate, bool inverse) const;
    state_type forward_candidates(state_type states) const;
    state_type graph_label_mask(predicate_type graph_predicate, bool inverse) const;
    bool accepts_forward(state_type states) const;
    bool accepts_backward(state_type states) const;
    struct active_predicate {
        predicate_type predicate = 0;
        state_type states = 0;
    };

    struct active_predicates_entry {
        absl::InlinedVector<active_predicate, 8> predicates;

        std::size_t size() const noexcept { return predicates.size(); }
        bool empty() const noexcept { return predicates.empty(); }
        const active_predicate& operator[](std::size_t i) const noexcept { return predicates[i]; }
        const active_predicate& front() const noexcept { return predicates.front(); }
        auto begin() const noexcept { return predicates.begin(); }
        auto end() const noexcept { return predicates.end(); }
    };

    active_predicates_entry active_predicates_forward(state_type states) const;
    active_predicates_entry active_predicates_forward_inverse(state_type states) const;
    active_predicates_entry active_predicates_backward(state_type states) const;
    active_predicates_entry active_predicates_backward_inverse(state_type states) const;
    const std::vector<label_type>& labels() const;
    expression_kind kind() const;
    const std::vector<label_type>& simple_labels() const;
};

using active_predicate = automaton::active_predicate;
using active_predicates_entry = automaton::active_predicates_entry;

} // namespace cgd::rpq

#endif // CGD_RPQ_AUTOMATON_HPP
