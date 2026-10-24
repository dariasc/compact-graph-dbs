#ifndef CGD_RPQ_BACKENDS_INDEX_HPP
#define CGD_RPQ_BACKENDS_INDEX_HPP

#include <cstdint>
#include <limits>
#include <utility>

#include <cgd/cltj/index/metatrie.hpp>
#include <cgd/cltj/index/compact.hpp>
#include <cgd/ring/index.hpp>
#include <cgd/ring/unidirectional_index.hpp>
#include <cgd/cltj/query/iterator.hpp>
#include <cgd/cltj/query/metatrie_iterator.hpp>
#include <cgd/rpq/backends/capabilities.hpp>
#include <cgd/rpq/backends/ring_wavelet.hpp>
#include <cgd/core/filter.hpp>

namespace cgd::rpq {
namespace detail {

template <class Predicates, class Leap, class Visit>
bool for_each_matching_predicate(const Predicates& predicates, std::size_t count, Leap&& leap, Visit&& visit) {
    std::size_t query_position = 0;
    while (query_position < count) {
        const auto index_predicate = leap(predicates[query_position].predicate);
        if (index_predicate == 0) {
            return true;
        }
        while (query_position < count && predicates[query_position].predicate < index_predicate) {
            ++query_position;
        }
        if (query_position == count) {
            return true;
        }
        if (predicates[query_position].predicate == index_predicate) {
            if (!visit(predicates[query_position])) {
                return false;
            }
            ++query_position;
        }
    }
    return true;
}

template <class Index, class Callback>
auto for_each_subject(Index& index, Callback&& callback) -> decltype(index.open_POS(), bool()) {
    auto interval = index.open_POS();
    for (auto subject = index.min_S(interval); subject != 0; subject = index.next_S(interval, subject + 1)) {
        if (!callback(subject)) {
            return false;
        }
    }
    return true;
}

template <class Index, class Callback>
auto for_each_object(Index& index, Callback&& callback) -> decltype(index.open_OSP(), bool()) {
    auto interval = index.open_OSP();
    for (auto object = index.min_O(interval); object != 0; object = index.next_O(interval, object + 1)) {
        if (!callback(object)) {
            return false;
        }
    }
    return true;
}

template <class Index, class Callback>
auto for_each_node(Index& index, Callback&& callback) -> decltype(index.open_POS(), index.open_OSP(), bool()) {
    auto subject_interval = index.open_POS();
    auto object_interval = index.open_OSP();
    auto subject = index.min_S(subject_interval);
    auto object = index.min_O(object_interval);
    while (subject != 0 || object != 0) {
        const auto node = object == 0 || (subject != 0 && subject < object) ? subject : object;
        if (!callback(node)) {
            return false;
        }
        if (subject == node) {
            subject = index.next_S(subject_interval, subject + 1);
        }
        if (object == node) {
            object = index.next_O(object_interval, object + 1);
        }
    }
    return true;
}

template <class Index, class Callback>
auto for_each_subject(Index& index, Callback&& callback)
    -> decltype(index.empty(), index.max_subject(), index.next_subject(uint64_t{}), bool()) {
    if (index.empty()) {
        return true;
    }
    const auto maximum = index.max_subject();
    for (uint64_t subject = index.next_subject(1); subject <= maximum;
         subject = subject == maximum ? maximum + 1 : index.next_subject(subject + 1)) {
        if (!callback(subject)) {
            return false;
        }
    }
    return true;
}

template <class Index, class Callback>
auto for_each_object(Index& index, Callback&& callback)
    -> decltype(index.empty(), index.max_object(), index.next_object(uint64_t{}), bool()) {
    if (index.empty()) {
        return true;
    }
    const auto maximum = index.max_object();
    for (uint64_t object = index.next_object(1); object <= maximum;
         object = object == maximum ? maximum + 1 : index.next_object(object + 1)) {
        if (!callback(object)) {
            return false;
        }
    }
    return true;
}

template <class Index, class Callback>
auto for_each_node(Index& index, Callback&& callback)
    -> decltype(index.empty(), index.max_subject(), index.max_object(), index.next_subject(uint64_t{}),
                index.next_object(uint64_t{}), bool()) {
    if (index.empty()) {
        return true;
    }
    const auto max_subject = index.max_subject();
    const auto max_object = index.max_object();
    uint64_t subject = index.next_subject(1);
    uint64_t object = index.next_object(1);
    while (subject <= max_subject || object <= max_object) {
        const auto node = object > max_object || (subject <= max_subject && subject < object) ? subject : object;
        if (!callback(node)) {
            return false;
        }
        if (subject == node) {
            subject = subject == max_subject ? max_subject + 1 : index.next_subject(subject + 1);
        }
        if (object == node) {
            object = object == max_object ? max_object + 1 : index.next_object(object + 1);
        }
    }
    return true;
}

template <class bwt_so_t, class bwt_p_t>
bool contains_subject(const cgd::ring::index<bwt_so_t, bwt_p_t>& index, uint64_t node) {
    return node <= index.max_s() && index.o_spo().get_C(node + 1) != index.o_spo().get_C(node);
}

template <class bwt_so_t, class bwt_p_t>
bool contains_object(const cgd::ring::index<bwt_so_t, bwt_p_t>& index, uint64_t node) {
    return node <= index.max_o() && index.p_spo().get_C(node + 1) != index.p_spo().get_C(node);
}

template <class bwt_t> bool contains_subject(const cgd::ring::unidirectional_index<bwt_t>& index, uint64_t node) {
    return node <= index.max_s() && index.p_ops().get_C(node + 1) != index.p_ops().get_C(node);
}

template <class bwt_t> bool contains_object(const cgd::ring::unidirectional_index<bwt_t>& index, uint64_t node) {
    return node <= index.max_o() && index.p_spo().get_C(node + 1) != index.p_spo().get_C(node);
}

template <class Index>
auto contains_subject(Index& index, uint64_t node)
    -> decltype(index.empty(), index.max_subject(), index.next_subject(node), bool()) {
    return !index.empty() && node <= index.max_subject() && index.next_subject(node) == node;
}

template <class Index>
auto contains_object(Index& index, uint64_t node)
    -> decltype(index.empty(), index.max_object(), index.next_object(node), bool()) {
    return !index.empty() && node <= index.max_object() && index.next_object(node) == node;
}

template <class Index> bool contains_node(Index& index, uint64_t node) {
    return contains_subject(index, node) || contains_object(index, node);
}

template <class Index>
uint64_t predicate_endpoint_cardinality(Index& index, uint64_t predicate, bool is_subject) {
    if constexpr (requires { index.get_trie(0); index.max_predicate(); }) {
        if (predicate == 0 || predicate > index.max_predicate()) {
            return 0;
        }
        const auto* trie = index.get_trie(is_subject ? 3 : 2);
        return trie->children(trie->nodeselect(predicate - 1, 0));
    } else if constexpr (supports_wavelet_evaluation_v<Index>) {
        return ring_wavelet_access<Index>::predicate_cardinality(index, predicate);
    } else {
        return 0;
    }
}

template <class Index, class Callback>
bool for_each_predicate_endpoint(Index& index, uint64_t predicate, bool is_subject, Callback&& callback) {
    if constexpr (requires { index.get_trie(0); index.max_predicate(); }) {
        if (predicate == 0 || predicate > index.max_predicate()) {
            return true;
        }
        const auto* trie = index.get_trie(is_subject ? 3 : 2);
        const auto parent = trie->nodeselect(predicate - 1, 0);
        const auto cnt = trie->children(parent);
        const auto beg = trie->first_child(parent);
        for (std::size_t i = 0; i < cnt; ++i) {
            if (!callback(static_cast<uint64_t>(trie->seq[beg + i]))) {
                return false;
            }
        }
        return true;
    } else {
        return is_subject ? for_each_subject(index, std::forward<Callback>(callback))
                          : for_each_object(index, std::forward<Callback>(callback));
    }
}

template <class Index>
auto outgoing_degree(Index& index, uint64_t subject) -> decltype(index.down_S(subject), uint64_t()) {
    if (subject == 0 || subject > index.max_s()) {
        return 0;
    }
    const auto interval = index.down_S(subject);
    return interval.empty() ? 0 : interval.size();
}

template <class Index>
auto incoming_degree(Index& index, uint64_t object) -> decltype(index.down_O(object), uint64_t()) {
    if (object == 0 || object > index.max_o()) {
        return 0;
    }
    const auto interval = index.down_O(object);
    return interval.empty() ? 0 : interval.size();
}

template <class Index>
auto outgoing_degree_up_to(Index& index, uint64_t subject, uint64_t limit)
    -> decltype(index.down_S(subject), uint64_t()) {
    return std::min(outgoing_degree(index, subject), limit);
}

template <class Index>
auto incoming_degree_up_to(Index& index, uint64_t object, uint64_t limit)
    -> decltype(index.down_O(object), uint64_t()) {
    return std::min(incoming_degree(index, object), limit);
}

template <bool Incoming, class Index, class Iterator>
uint64_t cltj_degree(Index& index, uint64_t node, uint64_t limit = std::numeric_limits<uint64_t>::max()) {
    cgd::ltj::triple_pattern pattern;
    if constexpr (Incoming) {
        pattern.var_s(0);
        pattern.var_p(1);
        pattern.const_o(node);
    } else {
        pattern.const_s(node);
        pattern.var_p(0);
        pattern.var_o(1);
    }
    constexpr uint8_t p_var = Incoming ? 1 : 0;
    Iterator iterator(&pattern, &index);
    uint64_t degree = 0;
    if (!iterator.is_empty()) {
        for (auto predicate = iterator.leap(p_var); predicate != 0; predicate = iterator.leap(p_var, predicate + 1)) {
            iterator.down(p_var, predicate);
            degree += iterator.subtree_size_fixed2();
            iterator.up(p_var);
            if (degree >= limit) {
                return limit;
            }
        }
    }
    return degree;
}

template <class Trie> uint64_t outgoing_degree(cgd::cltj::cltj_index_spo_lite<Trie>& index, uint64_t subject) {
    using iterator_type = cgd::cltj::iterator<cgd::cltj::cltj_index_spo_lite<Trie>, uint8_t, uint64_t>;
    return cltj_degree<false, cgd::cltj::cltj_index_spo_lite<Trie>, iterator_type>(index, subject);
}

template <class Trie> uint64_t outgoing_degree(cgd::cltj::cltj_index_metatrie<Trie>& index, uint64_t subject) {
    using iterator_type = cgd::cltj::metatrie_iterator<cgd::cltj::cltj_index_metatrie<Trie>, uint8_t, uint64_t>;
    return cltj_degree<false, cgd::cltj::cltj_index_metatrie<Trie>, iterator_type>(index, subject);
}

template <class Trie> uint64_t incoming_degree(cgd::cltj::cltj_index_spo_lite<Trie>& index, uint64_t object) {
    using iterator_type = cgd::cltj::iterator<cgd::cltj::cltj_index_spo_lite<Trie>, uint8_t, uint64_t>;
    return cltj_degree<true, cgd::cltj::cltj_index_spo_lite<Trie>, iterator_type>(index, object);
}

template <class Trie> uint64_t incoming_degree(cgd::cltj::cltj_index_metatrie<Trie>& index, uint64_t object) {
    using iterator_type = cgd::cltj::metatrie_iterator<cgd::cltj::cltj_index_metatrie<Trie>, uint8_t, uint64_t>;
    return cltj_degree<true, cgd::cltj::cltj_index_metatrie<Trie>, iterator_type>(index, object);
}

template <class Trie>
uint64_t outgoing_degree_up_to(cgd::cltj::cltj_index_spo_lite<Trie>& index, uint64_t subject, uint64_t limit) {
    using iterator_type = cgd::cltj::iterator<cgd::cltj::cltj_index_spo_lite<Trie>, uint8_t, uint64_t>;
    return cltj_degree<false, cgd::cltj::cltj_index_spo_lite<Trie>, iterator_type>(index, subject, limit);
}

template <class Trie>
uint64_t outgoing_degree_up_to(cgd::cltj::cltj_index_metatrie<Trie>& index, uint64_t subject, uint64_t limit) {
    using iterator_type = cgd::cltj::metatrie_iterator<cgd::cltj::cltj_index_metatrie<Trie>, uint8_t, uint64_t>;
    return cltj_degree<false, cgd::cltj::cltj_index_metatrie<Trie>, iterator_type>(index, subject, limit);
}

template <class Trie>
uint64_t incoming_degree_up_to(cgd::cltj::cltj_index_spo_lite<Trie>& index, uint64_t object, uint64_t limit) {
    using iterator_type = cgd::cltj::iterator<cgd::cltj::cltj_index_spo_lite<Trie>, uint8_t, uint64_t>;
    return cltj_degree<true, cgd::cltj::cltj_index_spo_lite<Trie>, iterator_type>(index, object, limit);
}

template <class Trie>
uint64_t incoming_degree_up_to(cgd::cltj::cltj_index_metatrie<Trie>& index, uint64_t object, uint64_t limit) {
    using iterator_type = cgd::cltj::metatrie_iterator<cgd::cltj::cltj_index_metatrie<Trie>, uint8_t, uint64_t>;
    return cltj_degree<true, cgd::cltj::cltj_index_metatrie<Trie>, iterator_type>(index, object, limit);
}

template <class Index, class Interval, class Callback>
bool for_each_incoming(Index& index, Interval& object_interval, Callback&& callback) {
    for (auto predicate = index.min_P_in_O(object_interval); predicate != 0;
         predicate = index.next_P_in_O(object_interval, predicate + 1)) {
        auto object_predicate_interval = index.down_O_P(object_interval, predicate);
        for (auto subject = index.min_S_in_OP(object_predicate_interval); subject != 0;
             subject = index.next_S_in_OP(object_predicate_interval, subject + 1)) {
            if (!callback(predicate, subject)) {
                return false;
            }
        }
    }
    return true;
}

template <class Index, class Interval, class Transition, class Enqueue>
bool for_each_incoming_matching(Index& index, Interval& object_interval, Transition&& transition, Enqueue&& enqueue) {
    for (auto predicate = index.min_P_in_O(object_interval); predicate != 0;
         predicate = index.next_P_in_O(object_interval, predicate + 1)) {
        const auto states = transition(predicate);
        if (states == 0) {
            continue;
        }
        auto object_predicate_interval = index.down_O_P(object_interval, predicate);
        for (auto subject = index.min_S_in_OP(object_predicate_interval); subject != 0;
             subject = index.next_S_in_OP(object_predicate_interval, subject + 1)) {
            if (!enqueue(subject, states)) {
                return false;
            }
        }
    }
    return true;
}

template <class Index> class index_view;

template <class bwt_so_t, class bwt_p_t> class index_view<cgd::ring::index<bwt_so_t, bwt_p_t>> {
  public:
    using index_type = cgd::ring::index<bwt_so_t, bwt_p_t>;
    using value_type = uint64_t;
    static constexpr bool use_predicate_intersection = false;

  private:
    index_type* m_index;

  public:
    explicit index_view(index_type& index) : m_index(&index) {}

    template <class Callback> bool for_each_outgoing(value_type subject, Callback&& callback) {
        auto subject_interval = m_index->down_S(subject);
        for (auto predicate = m_index->min_P_in_S(subject_interval, subject); predicate != 0;
             predicate = m_index->next_P_in_S(subject_interval, subject, predicate + 1)) {
            auto subject_predicate_interval = m_index->down_S_P(subject_interval, subject, predicate);
            for (auto object = m_index->min_O_in_SP(subject_predicate_interval); object != 0;
                 object = m_index->next_O_in_SP(subject_predicate_interval, object + 1)) {
                if (!callback(predicate, object)) {
                    return false;
                }
            }
        }
        return true;
    }

    template <class Transition, class Enqueue>
    bool for_each_outgoing_matching(value_type subject, Transition&& transition, Enqueue&& enqueue) {
        auto subject_interval = m_index->down_S(subject);
        for (auto predicate = m_index->min_P_in_S(subject_interval, subject); predicate != 0;
             predicate = m_index->next_P_in_S(subject_interval, subject, predicate + 1)) {
            const auto states = transition(predicate);
            if (states == 0) {
                continue;
            }
            auto subject_predicate_interval = m_index->down_S_P(subject_interval, subject, predicate);
            for (auto object = m_index->min_O_in_SP(subject_predicate_interval); object != 0;
                 object = m_index->next_O_in_SP(subject_predicate_interval, object + 1)) {
                if (!enqueue(object, states)) {
                    return false;
                }
            }
        }
        return true;
    }

    template <class Callback> bool for_each_incoming(value_type object, Callback&& callback) {
        auto object_interval = m_index->down_O(object);
        return detail::for_each_incoming(*m_index, object_interval, std::forward<Callback>(callback));
    }

    template <class Transition, class Enqueue>
    bool for_each_incoming_matching(value_type object, Transition&& transition, Enqueue&& enqueue) {
        auto object_interval = m_index->down_O(object);
        return detail::for_each_incoming_matching(*m_index, object_interval, std::forward<Transition>(transition),
                                                  std::forward<Enqueue>(enqueue));
    }

    template <class Callback>
    bool for_each_outgoing(value_type subject, value_type wanted_predicate, Callback&& callback) {
        if constexpr (has_sp_filter_v<index_type>) {
            if (!m_index->filter_sp().contains2(subject, wanted_predicate)) {
                return true;
            }
        }
        auto subject_interval = m_index->down_S(subject);
        auto interval = m_index->down_S_P(subject_interval, subject, wanted_predicate);
        if (interval.empty()) {
            return true;
        }
        for (auto object = m_index->min_O_in_SP(interval); object != 0;
             object = m_index->next_O_in_SP(interval, object + 1)) {
            if (!callback(object)) {
                return false;
            }
        }
        return true;
    }

    template <class Callback>
    bool for_each_incoming(value_type object, value_type wanted_predicate, Callback&& callback) {
        if constexpr (has_po_filter_v<index_type>) {
            if (!m_index->filter_po().contains2(wanted_predicate, object)) {
                return true;
            }
        }
        auto object_interval = m_index->down_O(object);
        auto interval = m_index->down_O_P(object_interval, wanted_predicate);
        if (interval.empty()) {
            return true;
        }
        for (auto subject = m_index->min_S_in_OP(interval); subject != 0;
             subject = m_index->next_S_in_OP(interval, subject + 1)) {
            if (!callback(subject)) {
                return false;
            }
        }
        return true;
    }
};

template <class bwt_t> class index_view<cgd::ring::unidirectional_index<bwt_t>> {
  public:
    using index_type = cgd::ring::unidirectional_index<bwt_t>;
    using value_type = uint64_t;
    static constexpr bool use_predicate_intersection = false;

  private:
    index_type* m_index;

  public:
    explicit index_view(index_type& index) : m_index(&index) {}

    template <class Callback> bool for_each_outgoing(value_type subject, Callback&& callback) {
        auto subject_interval = m_index->down_S(subject);
        for (auto predicate = m_index->min_P_in_S(subject_interval); predicate != 0;
             predicate = m_index->next_P_in_S(subject_interval, predicate + 1)) {
            auto subject_predicate_interval = m_index->down_S_P(subject_interval, predicate);
            for (auto object = m_index->min_O_in_SP(subject_predicate_interval); object != 0;
                 object = m_index->next_O_in_SP(subject_predicate_interval, object + 1)) {
                if (!callback(predicate, object)) {
                    return false;
                }
            }
        }
        return true;
    }

    template <class Transition, class Enqueue>
    bool for_each_outgoing_matching(value_type subject, Transition&& transition, Enqueue&& enqueue) {
        auto subject_interval = m_index->down_S(subject);
        for (auto predicate = m_index->min_P_in_S(subject_interval); predicate != 0;
             predicate = m_index->next_P_in_S(subject_interval, predicate + 1)) {
            const auto states = transition(predicate);
            if (states == 0) {
                continue;
            }
            auto subject_predicate_interval = m_index->down_S_P(subject_interval, predicate);
            for (auto object = m_index->min_O_in_SP(subject_predicate_interval); object != 0;
                 object = m_index->next_O_in_SP(subject_predicate_interval, object + 1)) {
                if (!enqueue(object, states)) {
                    return false;
                }
            }
        }
        return true;
    }

    template <class Callback> bool for_each_incoming(value_type object, Callback&& callback) {
        auto object_interval = m_index->down_O(object);
        return detail::for_each_incoming(*m_index, object_interval, std::forward<Callback>(callback));
    }

    template <class Transition, class Enqueue>
    bool for_each_incoming_matching(value_type object, Transition&& transition, Enqueue&& enqueue) {
        auto object_interval = m_index->down_O(object);
        return detail::for_each_incoming_matching(*m_index, object_interval, std::forward<Transition>(transition),
                                                  std::forward<Enqueue>(enqueue));
    }

    template <class Callback>
    bool for_each_outgoing(value_type subject, value_type wanted_predicate, Callback&& callback) {
        if constexpr (has_sp_filter_v<index_type>) {
            if (!m_index->filter_sp().contains2(subject, wanted_predicate)) {
                return true;
            }
        }
        auto subject_interval = m_index->down_S(subject);
        auto interval = m_index->down_S_P(subject_interval, wanted_predicate);
        if (interval.empty()) {
            return true;
        }
        for (auto object = m_index->min_O_in_SP(interval); object != 0;
             object = m_index->next_O_in_SP(interval, object + 1)) {
            if (!callback(object)) {
                return false;
            }
        }
        return true;
    }

    template <class Callback>
    bool for_each_incoming(value_type object, value_type wanted_predicate, Callback&& callback) {
        if constexpr (has_po_filter_v<index_type>) {
            if (!m_index->filter_po().contains2(wanted_predicate, object)) {
                return true;
            }
        }
        auto object_interval = m_index->down_O(object);
        auto interval = m_index->down_O_P(object_interval, wanted_predicate);
        if (interval.empty()) {
            return true;
        }
        for (auto subject = m_index->min_S_in_OP(interval); subject != 0;
             subject = m_index->next_S_in_OP(interval, subject + 1)) {
            if (!callback(subject)) {
                return false;
            }
        }
        return true;
    }
};

template <class Index, class Iterator> class cltj_index_view {
  public:
    using index_type = Index;
    using value_type = uint64_t;
    using iterator_type = Iterator;
    static constexpr bool use_predicate_intersection = true;

  private:
    index_type* m_index;

    template <bool Incoming, class Callback> bool for_each_incident(value_type node, Callback&& callback) {
        cgd::ltj::triple_pattern pattern;
        if constexpr (Incoming) {
            pattern.var_s(0);
            pattern.var_p(1);
            pattern.const_o(node);
        } else {
            pattern.const_s(node);
            pattern.var_p(0);
            pattern.var_o(1);
        }
        constexpr uint8_t p_var = Incoming ? 1 : 0;
        iterator_type iterator(&pattern, m_index);
        if (iterator.is_empty()) {
            return true;
        }
        for (auto predicate = iterator.leap(p_var); predicate != 0; predicate = iterator.leap(p_var, predicate + 1)) {
            iterator.down(p_var, predicate);
            const bool keep_going = iterator.for_each_child([&](uint32_t target) {
                return callback(predicate, target);
            });
            iterator.up(p_var);
            if (!keep_going) {
                return false;
            }
        }
        return true;
    }

    template <bool Incoming, class Transition, class Enqueue>
    bool for_each_incident_matching(value_type node, Transition&& transition, Enqueue&& enqueue) {
        cgd::ltj::triple_pattern pattern;
        if constexpr (Incoming) {
            pattern.var_s(0);
            pattern.var_p(1);
            pattern.const_o(node);
        } else {
            pattern.const_s(node);
            pattern.var_p(0);
            pattern.var_o(1);
        }
        constexpr uint8_t p_var = Incoming ? 1 : 0;
        iterator_type iterator(&pattern, m_index);
        if (iterator.is_empty()) {
            return true;
        }
        for (auto predicate = iterator.leap(p_var); predicate != 0; predicate = iterator.leap(p_var, predicate + 1)) {
            const auto states = transition(predicate);
            if (states == 0) {
                continue;
            }
            iterator.down(p_var, predicate);
            const bool keep_going = iterator.for_each_child([&](uint32_t target) {
                return enqueue(target, states);
            });
            iterator.up(p_var);
            if (!keep_going) {
                return false;
            }
        }
        return true;
    }

    template <bool Incoming, class Callback>
    bool for_each_incident_exact(value_type node, value_type predicate, Callback&& callback) {
        if constexpr (Incoming) {
            if constexpr (has_po_filter_v<index_type>) {
                if (!m_index->filter_po().contains2(predicate, node)) {
                    return true;
                }
            }
        } else {
            if constexpr (has_sp_filter_v<index_type>) {
                if (!m_index->filter_sp().contains2(node, predicate)) {
                    return true;
                }
            }
        }
        cgd::ltj::triple_pattern pattern;
        if constexpr (Incoming) {
            pattern.var_s(0);
            pattern.const_p(predicate);
            pattern.const_o(node);
        } else {
            pattern.const_s(node);
            pattern.const_p(predicate);
            pattern.var_o(0);
        }
        iterator_type iterator(&pattern, m_index);
        if (iterator.is_empty()) {
            return true;
        }
        return iterator.for_each_child([&](uint32_t target) {
            return callback(target);
        });
    }

    template <bool Incoming, class Predicates, class Callback>
    bool for_each_matching_incident(value_type node, const Predicates& predicates, std::size_t count,
                                    Callback&& callback) {
        cgd::ltj::triple_pattern pattern;
        if constexpr (Incoming) {
            pattern.var_s(0);
            pattern.var_p(1);
            pattern.const_o(node);
        } else {
            pattern.const_s(node);
            pattern.var_p(0);
            pattern.var_o(1);
        }
        constexpr uint8_t p_var = Incoming ? 1 : 0;
        iterator_type iterator(&pattern, m_index);
        if (iterator.is_empty()) {
            return true;
        }
        auto leap = [&](uint64_t predicate) { return iterator.leap(p_var, predicate); };
        auto visit = [&](const auto& predicate) {
            iterator.down(p_var, predicate.predicate);
            const bool keep_going = iterator.for_each_child([&](uint32_t target) {
                return callback(target, predicate.states);
            });
            iterator.up(p_var);
            return keep_going;
        };
        return detail::for_each_matching_predicate(predicates, count, leap, visit);
    }

  public:
    explicit cltj_index_view(index_type& index) : m_index(&index) {}

    template <class Callback> bool for_each_outgoing(value_type subject, Callback&& callback) {
        return for_each_incident<false>(subject, std::forward<Callback>(callback));
    }

    template <class Transition, class Enqueue>
    bool for_each_outgoing_matching(value_type subject, Transition&& transition, Enqueue&& enqueue) {
        return for_each_incident_matching<false>(subject, std::forward<Transition>(transition),
                                                 std::forward<Enqueue>(enqueue));
    }

    template <class Callback> bool for_each_incoming(value_type object, Callback&& callback) {
        return for_each_incident<true>(object, std::forward<Callback>(callback));
    }

    template <class Transition, class Enqueue>
    bool for_each_incoming_matching(value_type object, Transition&& transition, Enqueue&& enqueue) {
        return for_each_incident_matching<true>(object, std::forward<Transition>(transition),
                                                std::forward<Enqueue>(enqueue));
    }

    template <class Callback> bool for_each_outgoing(value_type subject, value_type predicate, Callback&& callback) {
        return for_each_incident_exact<false>(subject, predicate, std::forward<Callback>(callback));
    }

    template <class Callback> bool for_each_incoming(value_type object, value_type predicate, Callback&& callback) {
        return for_each_incident_exact<true>(object, predicate, std::forward<Callback>(callback));
    }

    template <class Predicates, class Callback>
    bool for_each_matching_outgoing(value_type subject, const Predicates& predicates, std::size_t count,
                                    Callback&& callback) {
        return for_each_matching_incident<false>(subject, predicates, count, std::forward<Callback>(callback));
    }

    template <class Predicates, class Callback>
    bool for_each_matching_incoming(value_type object, const Predicates& predicates, std::size_t count,
                                    Callback&& callback) {
        return for_each_matching_incident<true>(object, predicates, count, std::forward<Callback>(callback));
    }
};

template <class Trie>
class index_view<cgd::cltj::cltj_index_spo_lite<Trie>>
    : public cltj_index_view<cgd::cltj::cltj_index_spo_lite<Trie>,
                                 cgd::cltj::iterator<cgd::cltj::cltj_index_spo_lite<Trie>, uint8_t, uint64_t>> {
    using base_type = cltj_index_view<cgd::cltj::cltj_index_spo_lite<Trie>,
                                          cgd::cltj::iterator<cgd::cltj::cltj_index_spo_lite<Trie>, uint8_t, uint64_t>>;

  public:
    using base_type::base_type;
};

template <class Trie>
class index_view<cgd::cltj::cltj_index_metatrie<Trie>>
    : public cltj_index_view<cgd::cltj::cltj_index_metatrie<Trie>,
                                 cgd::cltj::metatrie_iterator<cgd::cltj::cltj_index_metatrie<Trie>, uint8_t, uint64_t>> {
    using base_type =
        cltj_index_view<cgd::cltj::cltj_index_metatrie<Trie>,
                            cgd::cltj::metatrie_iterator<cgd::cltj::cltj_index_metatrie<Trie>, uint8_t, uint64_t>>;

  public:
    using base_type::base_type;
};

template <class Index, class Config>
class index_view<cgd::filtered_index<Index, Config>> {
  public:
    using index_type = cgd::filtered_index<Index, Config>;
    using value_type = uint64_t;
    static constexpr bool use_predicate_intersection = index_view<Index>::use_predicate_intersection;

  private:
    index_type* m_index;
    index_view<Index> m_base_view;

  public:
    explicit index_view(index_type& index) : m_index(&index), m_base_view(static_cast<Index&>(index)) {}

    template <class Callback> bool for_each_outgoing(value_type subject, Callback&& callback) {
        return m_base_view.for_each_outgoing(subject, std::forward<Callback>(callback));
    }

    template <class Transition, class Enqueue>
    bool for_each_outgoing_matching(value_type subject, Transition&& transition, Enqueue&& enqueue) {
        return m_base_view.for_each_outgoing_matching(subject, std::forward<Transition>(transition),
                                                      std::forward<Enqueue>(enqueue));
    }

    template <class Callback> bool for_each_incoming(value_type object, Callback&& callback) {
        return m_base_view.for_each_incoming(object, std::forward<Callback>(callback));
    }

    template <class Transition, class Enqueue>
    bool for_each_incoming_matching(value_type object, Transition&& transition, Enqueue&& enqueue) {
        return m_base_view.for_each_incoming_matching(object, std::forward<Transition>(transition),
                                                      std::forward<Enqueue>(enqueue));
    }

    template <class Callback>
    bool for_each_outgoing(value_type subject, value_type wanted_predicate, Callback&& callback) {
        if constexpr (Config::has_sp) {
            if (!m_index->filter_sp().contains2(subject, wanted_predicate)) {
                return true;
            }
        }
        return m_base_view.for_each_outgoing(subject, wanted_predicate, std::forward<Callback>(callback));
    }

    template <class Callback>
    bool for_each_incoming(value_type object, value_type wanted_predicate, Callback&& callback) {
        if constexpr (Config::has_po) {
            if (!m_index->filter_po().contains2(wanted_predicate, object)) {
                return true;
            }
        }
        return m_base_view.for_each_incoming(object, wanted_predicate, std::forward<Callback>(callback));
    }

    template <class Predicates, class Callback>
    bool for_each_matching_outgoing(value_type subject, const Predicates& predicates, std::size_t count,
                                    Callback&& callback) {
        if constexpr (requires { m_base_view.for_each_matching_outgoing(subject, predicates, count, callback); }) {
            return m_base_view.for_each_matching_outgoing(subject, predicates, count, std::forward<Callback>(callback));
        } else {
            return false;
        }
    }

    template <class Predicates, class Callback>
    bool for_each_matching_incoming(value_type object, const Predicates& predicates, std::size_t count,
                                    Callback&& callback) {
        if constexpr (requires { m_base_view.for_each_matching_incoming(object, predicates, count, callback); }) {
            return m_base_view.for_each_matching_incoming(object, predicates, count, std::forward<Callback>(callback));
        } else {
            return false;
        }
    }
};

} // namespace detail
} // namespace rpq

#endif // CGD_RPQ_BACKENDS_INDEX_HPP
