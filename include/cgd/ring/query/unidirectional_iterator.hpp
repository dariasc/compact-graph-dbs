/*
 * unidirectional_iterator.hpp
 * Copyright (C) 2020 Adrián Gómez Brandón
 * Copyright (C) 2020 Adrián Soto
 *
 *
 * This is free software: you can redistribute it and/or modify it
 * under the terms of the GNU General Public License as published by the
 * Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This software is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along
 * with this program.  If not, see <http://www.gnu.org/licenses/>.
 */

#ifndef CGD_RING_QUERY_UNIDIRECTIONAL_ITERATOR_HPP
#define CGD_RING_QUERY_UNIDIRECTIONAL_ITERATOR_HPP

#include <array>
#include <cstdint>
#include <vector>

#include <cgd/ring/storage/interval.hpp>
#include <cgd/ring/query/range_iterator.hpp>
#include <cgd/ring/query/wavelet_intersect.hpp>
#include <cgd/rdf/types.hpp>
#include <cgd/ltj/triple_pattern.hpp>

namespace cgd::ring {

template <class ring_t, class var_t, class cons_t> class unidirectional_iterator {
  public:
    typedef cons_t value_type;
    typedef var_t var_type;
    typedef ring_t ring_type;
    typedef ring_type index_scheme_type;
    typedef uint64_t size_type;
    typedef typename ring_type::bwt_type::wm_type wm_type;
    struct wm_data_type {
        const wm_type* wm_ptr;
        sdsl::range_type range;
    };
    using wm_intersect_workspace_type = wavelet_intersect_workspace;
    static constexpr bool supports_byte_wm_intersect = requires { wm_type::is_multiary; };
    typedef wavelet_range_iterator<typename ring_type::bwt_type::wm_type> wt_iterator_type;

  private:
    const cgd::ltj::triple_pattern* m_ptr_triple_pattern = nullptr;
    ring_type* m_ptr_ring = nullptr;
    std::array<bwt_interval, 3> m_intervals{};
    std::array<cgd::rdf::state_type, 3> m_state{};
    size_type m_level = 0;
    bool m_is_empty = false;
    wt_iterator_type m_last_iterator;

  public:
    unidirectional_iterator() = default;

    unidirectional_iterator(const cgd::ltj::triple_pattern* triple, ring_type* ring) {
        m_ptr_triple_pattern = triple;
        m_ptr_ring = ring;
        m_intervals[0] = m_ptr_ring->open_POS();
        if (!m_ptr_triple_pattern->s_is_variable() && !m_ptr_triple_pattern->p_is_variable() &&
            !m_ptr_triple_pattern->o_is_variable()) {
            // S -> O -> P avoids forward steps.

            auto s_aux = m_ptr_ring->next_S(m_intervals[0], m_ptr_triple_pattern->term_s.value);
            if (s_aux != m_ptr_triple_pattern->term_s.value) {
                m_is_empty = true;
                return;
            }
            m_state[0] = cgd::rdf::s;

            m_intervals[1] = m_ptr_ring->down_S(s_aux);
            auto o_aux = m_ptr_ring->next_O_in_S(m_intervals[1], m_ptr_triple_pattern->term_o.value);
            if (o_aux != m_ptr_triple_pattern->term_o.value) {
                m_is_empty = true;
                return;
            }
            m_state[1] = cgd::rdf::o;

            m_intervals[2] = m_ptr_ring->down_S_O(m_intervals[1], o_aux);
            auto p_aux = m_ptr_ring->next_P_in_SO(m_intervals[2], m_ptr_triple_pattern->term_p.value);
            if (p_aux != m_ptr_triple_pattern->term_p.value) {
                m_is_empty = true;
                return;
            }
            m_state[2] = cgd::rdf::p;

            m_level = 3;
        } else if (!m_ptr_triple_pattern->s_is_variable() && !m_ptr_triple_pattern->p_is_variable()) {
            // S -> P uses the shallower P wavelet matrix (m_bwt_p_ops) on the smaller S interval.

            auto s_aux = m_ptr_ring->next_S(m_intervals[0], m_ptr_triple_pattern->term_s.value);
            if (s_aux != m_ptr_triple_pattern->term_s.value) {
                m_is_empty = true;
                return;
            }
            m_state[0] = cgd::rdf::s;

            m_intervals[1] = m_ptr_ring->down_S(s_aux);
            auto p_aux = m_ptr_ring->next_P_in_S(m_intervals[1], m_ptr_triple_pattern->term_p.value);
            if (p_aux != m_ptr_triple_pattern->term_p.value) {
                m_is_empty = true;
                return;
            }
            m_state[1] = cgd::rdf::p;

            m_intervals[2] = m_ptr_ring->down_S_P(m_intervals[1], p_aux);
            m_level = 2;
        } else if (!m_ptr_triple_pattern->p_is_variable() && !m_ptr_triple_pattern->o_is_variable()) {
            // O -> P avoids forward steps.

            auto o_aux = m_ptr_ring->next_O(m_intervals[0], m_ptr_triple_pattern->term_o.value);
            if (o_aux != m_ptr_triple_pattern->term_o.value) {
                m_is_empty = true;
                return;
            }
            m_state[0] = cgd::rdf::o;

            m_intervals[1] = m_ptr_ring->down_O(o_aux);
            auto p_aux = m_ptr_ring->next_P_in_O(m_intervals[1], m_ptr_triple_pattern->term_p.value);
            if (p_aux != m_ptr_triple_pattern->term_p.value) {
                m_is_empty = true;
                return;
            }
            m_state[1] = cgd::rdf::p;

            m_intervals[2] = m_ptr_ring->down_O_P(m_intervals[1], p_aux);
            m_level = 2;
        } else if (!m_ptr_triple_pattern->s_is_variable() && !m_ptr_triple_pattern->o_is_variable()) {
            // S -> O avoids forward steps.

            auto s_aux = m_ptr_ring->next_S(m_intervals[0], m_ptr_triple_pattern->term_s.value);
            if (s_aux != m_ptr_triple_pattern->term_s.value) {
                m_is_empty = true;
                return;
            }
            m_state[0] = cgd::rdf::s;

            m_intervals[1] = m_ptr_ring->down_S(s_aux);
            auto o_aux = m_ptr_ring->next_O_in_S(m_intervals[1], m_ptr_triple_pattern->term_o.value);
            if (o_aux != m_ptr_triple_pattern->term_o.value) {
                m_is_empty = true;
                return;
            }
            m_state[1] = cgd::rdf::o;

            m_intervals[2] = m_ptr_ring->down_S_O(m_intervals[1], o_aux);
            m_level = 2;
        } else if (!m_ptr_triple_pattern->s_is_variable()) {
            auto s_aux = m_ptr_ring->next_S(m_intervals[0], m_ptr_triple_pattern->term_s.value);
            if (s_aux != m_ptr_triple_pattern->term_s.value) {
                m_is_empty = true;
                return;
            }
            m_state[0] = cgd::rdf::s;

            m_intervals[1] = m_ptr_ring->down_S(s_aux);
            m_level = 1;
        } else if (!m_ptr_triple_pattern->p_is_variable()) {
            auto p_aux = m_ptr_ring->next_P(m_intervals[0], m_ptr_triple_pattern->term_p.value);
            if (p_aux != m_ptr_triple_pattern->term_p.value) {
                m_is_empty = true;
                return;
            }
            m_state[0] = cgd::rdf::p;

            m_intervals[1] = m_ptr_ring->down_P(p_aux);
            m_level = 1;
        } else if (!m_ptr_triple_pattern->o_is_variable()) {
            auto o_aux = m_ptr_ring->next_O(m_intervals[0], m_ptr_triple_pattern->term_o.value);
            if (o_aux != m_ptr_triple_pattern->term_o.value) {
                m_is_empty = true;
                return;
            }
            m_state[0] = cgd::rdf::o;

            m_intervals[1] = m_ptr_ring->down_O(o_aux);
            m_level = 1;
        }
    }

    size_type level() const {
        return m_level;
    }

    const std::array<cgd::rdf::state_type, 3>& state() const {
        return m_state;
    }

    inline bool is_variable_subject(var_type var) const {
        return m_ptr_triple_pattern->term_s.is_variable && var == m_ptr_triple_pattern->term_s.value;
    }

    inline bool is_variable_predicate(var_type var) const {
        return m_ptr_triple_pattern->term_p.is_variable && var == m_ptr_triple_pattern->term_p.value;
    }

    inline bool is_variable_object(var_type var) const {
        return m_ptr_triple_pattern->term_o.is_variable && var == m_ptr_triple_pattern->term_o.value;
    }

    inline bool is_empty() const {
        return m_is_empty;
    }

    void leap_done() {}

    void down(var_type var, size_type c) {
        if (m_level > 2)
            return;
        if (m_level == 0) {
            if (is_variable_subject(var)) {
                m_intervals[1] = m_ptr_ring->down_S(c);
                m_state[m_level] = cgd::rdf::s;
            } else if (is_variable_predicate(var)) {
                m_intervals[1] = m_ptr_ring->down_P(c);
                m_state[m_level] = cgd::rdf::p;
            } else {
                m_intervals[1] = m_ptr_ring->down_O(c);
                m_state[m_level] = cgd::rdf::o;
            }
        } else if (m_level == 1) {
            if (m_state[0] == cgd::rdf::s) {
                if (is_variable_predicate(var)) {
                    m_intervals[2] = m_ptr_ring->down_S_P(m_intervals[1], c);
                    m_state[m_level] = cgd::rdf::p;
                } else {
                    m_intervals[2] = m_ptr_ring->down_S_O(m_intervals[1], c);
                    m_state[m_level] = cgd::rdf::o;
                }
            } else if (m_state[0] == cgd::rdf::p) {
                if (is_variable_subject(var)) {
                    m_intervals[2] = m_ptr_ring->down_P_S(m_intervals[1], c);
                    m_state[m_level] = cgd::rdf::s;
                } else {
                    m_intervals[2] = m_ptr_ring->down_P_O(m_intervals[1], c);
                    m_state[m_level] = cgd::rdf::o;
                }
            } else {
                if (is_variable_subject(var)) {
                    m_intervals[2] = m_ptr_ring->down_O_S(m_intervals[1], c);
                    m_state[m_level] = cgd::rdf::s;
                } else {
                    m_intervals[2] = m_ptr_ring->down_O_P(m_intervals[1], c);
                    m_state[m_level] = cgd::rdf::p;
                }
            }
        }
        ++m_level;
    }

    void down(var_type var, size_type c, size_type) {
        down(var, c);
    }

    const typename ring_type::bwt_type* target_bwt_for_down(var_type var) const
        requires (supports_byte_wm_intersect) {
        if (m_level != 1) return nullptr;
        if (m_state[0] == cgd::rdf::s) {
            return is_variable_predicate(var) ? &m_ptr_ring->o_ops() : &m_ptr_ring->p_spo();
        }
        if (m_state[0] == cgd::rdf::p) {
            return is_variable_subject(var) ? &m_ptr_ring->o_spo() : &m_ptr_ring->s_ops();
        }
        return is_variable_subject(var) ? &m_ptr_ring->p_ops() : &m_ptr_ring->s_spo();
    }

    void down_with_ranks_and_offset(var_type var, size_type c, uint64_t r_l, uint64_t r_r, uint64_t off) {
        if (m_level == 1) {
            if (m_state[0] == cgd::rdf::s) {
                m_state[1] = is_variable_predicate(var) ? cgd::rdf::p : cgd::rdf::o;
            } else if (m_state[0] == cgd::rdf::p) {
                m_state[1] = is_variable_subject(var) ? cgd::rdf::s : cgd::rdf::o;
            } else {
                m_state[1] = is_variable_subject(var) ? cgd::rdf::s : cgd::rdf::p;
            }
            m_intervals[2] = bwt_interval(r_l + off, r_r + off);
            ++m_level;
            return;
        }
        down(var, c);
    }

    void down_with_ranks(var_type var, size_type c, uint64_t r_l, uint64_t r_r) {
        if (m_level == 1) {
            uint64_t off = 0;
            if (m_state[0] == cgd::rdf::s) {
                if (is_variable_predicate(var)) {
                    off = m_ptr_ring->o_ops().get_C(c);
                    m_state[1] = cgd::rdf::p;
                } else {
                    off = m_ptr_ring->p_spo().get_C(c);
                    m_state[1] = cgd::rdf::o;
                }
            } else if (m_state[0] == cgd::rdf::p) {
                if (is_variable_subject(var)) {
                    off = m_ptr_ring->o_spo().get_C(c);
                    m_state[1] = cgd::rdf::s;
                } else {
                    off = m_ptr_ring->s_ops().get_C(c);
                    m_state[1] = cgd::rdf::o;
                }
            } else {
                if (is_variable_subject(var)) {
                    off = m_ptr_ring->p_ops().get_C(c);
                    m_state[1] = cgd::rdf::s;
                } else {
                    off = m_ptr_ring->s_spo().get_C(c);
                    m_state[1] = cgd::rdf::p;
                }
            }
            m_intervals[2] = bwt_interval(r_l + off, r_r + off);
            ++m_level;
            return;
        }
        down(var, c);
    }

    inline bool is_backward_compatible(var_type) const {
        return true;
    }

    void up(var_type) {
        if (m_level == 0)
            return;
        --m_level;
    }

    value_type leap(var_type var) {
        if (m_level == 0) {
            if (is_variable_subject(var)) {
                return m_ptr_ring->min_S(m_intervals[0]);
            } else if (is_variable_predicate(var)) {
                return m_ptr_ring->min_P(m_intervals[0]);
            } else {
                return m_ptr_ring->min_O(m_intervals[0]);
            }
        } else if (m_level == 1) {
            if (m_state[0] == cgd::rdf::s) {
                if (is_variable_predicate(var)) {
                    return m_ptr_ring->min_P_in_S(m_intervals[1]);
                } else {
                    return m_ptr_ring->min_O_in_S(m_intervals[1]);
                }
            } else if (m_state[0] == cgd::rdf::p) {
                if (is_variable_subject(var)) {
                    return m_ptr_ring->min_S_in_P(m_intervals[1]);
                } else {
                    return m_ptr_ring->min_O_in_P(m_intervals[1]);
                }
            } else {
                if (is_variable_subject(var)) {
                    return m_ptr_ring->min_S_in_O(m_intervals[1]);
                } else {
                    return m_ptr_ring->min_P_in_O(m_intervals[1]);
                }
            }
        } else {
            if (m_state[0] == cgd::rdf::s && m_state[1] == cgd::rdf::p) {
                return m_ptr_ring->min_O_in_SP(m_intervals[2]);
            } else if (m_state[0] == cgd::rdf::p && m_state[1] == cgd::rdf::s) {
                return m_ptr_ring->min_O_in_PS(m_intervals[2]);
            } else if (m_state[0] == cgd::rdf::p && m_state[1] == cgd::rdf::o) {
                return m_ptr_ring->min_S_in_PO(m_intervals[2]);
            } else if (m_state[0] == cgd::rdf::o && m_state[1] == cgd::rdf::p) {
                return m_ptr_ring->min_S_in_OP(m_intervals[2]);
            } else if (m_state[0] == cgd::rdf::o && m_state[1] == cgd::rdf::s) {
                return m_ptr_ring->min_P_in_OS(m_intervals[2]);
            } else {
                return m_ptr_ring->min_P_in_SO(m_intervals[2]);
            }
        }
    }

    value_type leap(var_type var, size_type c) {
        if (m_level == 0) {
            if (is_variable_subject(var)) {
                return m_ptr_ring->next_S(m_intervals[0], c);
            } else if (is_variable_predicate(var)) {
                return m_ptr_ring->next_P(m_intervals[0], c);
            } else {
                return m_ptr_ring->next_O(m_intervals[0], c);
            }
        } else if (m_level == 1) {
            if (m_state[0] == cgd::rdf::s) {
                if (is_variable_predicate(var)) {
                    return m_ptr_ring->next_P_in_S(m_intervals[1], c);
                } else {
                    return m_ptr_ring->next_O_in_S(m_intervals[1], c);
                }
            } else if (m_state[0] == cgd::rdf::p) {
                if (is_variable_subject(var)) {
                    return m_ptr_ring->next_S_in_P(m_intervals[1], c);
                } else {
                    return m_ptr_ring->next_O_in_P(m_intervals[1], c);
                }
            } else {
                if (is_variable_subject(var)) {
                    return m_ptr_ring->next_S_in_O(m_intervals[1], c);
                } else {
                    return m_ptr_ring->next_P_in_O(m_intervals[1], c);
                }
            }
        } else {
            if (m_state[0] == cgd::rdf::s && m_state[1] == cgd::rdf::p) {
                return m_ptr_ring->next_O_in_SP(m_intervals[2], c);
            } else if (m_state[0] == cgd::rdf::p && m_state[1] == cgd::rdf::s) {
                return m_ptr_ring->next_O_in_PS(m_intervals[2], c);
            } else if (m_state[0] == cgd::rdf::p && m_state[1] == cgd::rdf::o) {
                return m_ptr_ring->next_S_in_PO(m_intervals[2], c);
            } else if (m_state[0] == cgd::rdf::o && m_state[1] == cgd::rdf::p) {
                return m_ptr_ring->next_S_in_OP(m_intervals[2], c);
            } else if (m_state[0] == cgd::rdf::o && m_state[1] == cgd::rdf::s) {
                return m_ptr_ring->next_P_in_OS(m_intervals[2], c);
            } else {
                return m_ptr_ring->next_P_in_SO(m_intervals[2], c);
            }
        }
    }

    bool supports(var_type var, size_type c) const {
        if (m_is_empty || c == 0 || m_level > 2) {
            return false;
        }
        if (m_level == 0) {
            if (is_variable_subject(var)) {
                return m_ptr_ring->has_S(c);
            } else if (is_variable_predicate(var)) {
                return m_ptr_ring->has_P(c);
            } else {
                return m_ptr_ring->has_O(c);
            }
        } else if (m_level == 1) {
            if (m_state[0] == cgd::rdf::s) {
                if (is_variable_predicate(var)) {
                    return m_ptr_ring->has_P_in_S(m_intervals[1], c);
                } else {
                    return m_ptr_ring->has_O_in_S(m_intervals[1], c);
                }
            } else if (m_state[0] == cgd::rdf::p) {
                if (is_variable_subject(var)) {
                    return m_ptr_ring->has_S_in_P(m_intervals[1], c);
                } else {
                    return m_ptr_ring->has_O_in_P(m_intervals[1], c);
                }
            } else {
                if (is_variable_subject(var)) {
                    return m_ptr_ring->has_S_in_O(m_intervals[1], c);
                } else {
                    return m_ptr_ring->has_P_in_O(m_intervals[1], c);
                }
            }
        } else {
            if (m_state[0] == cgd::rdf::s && m_state[1] == cgd::rdf::p) {
                return m_ptr_ring->has_O_in_SP(m_intervals[2], c);
            } else if (m_state[0] == cgd::rdf::p && m_state[1] == cgd::rdf::s) {
                return m_ptr_ring->has_O_in_PS(m_intervals[2], c);
            } else if (m_state[0] == cgd::rdf::p && m_state[1] == cgd::rdf::o) {
                return m_ptr_ring->has_S_in_PO(m_intervals[2], c);
            } else if (m_state[0] == cgd::rdf::o && m_state[1] == cgd::rdf::p) {
                return m_ptr_ring->has_S_in_OP(m_intervals[2], c);
            } else if (m_state[0] == cgd::rdf::o && m_state[1] == cgd::rdf::s) {
                return m_ptr_ring->has_P_in_OS(m_intervals[2], c);
            } else {
                return m_ptr_ring->has_P_in_SO(m_intervals[2], c);
            }
        }
    }

    inline wm_data_type get_wm_data(var_type var) {
        sdsl::range_type range{m_intervals[m_level].left(), m_intervals[m_level].right()};
        if (m_level == 0) {
            if (is_variable_subject(var)) {
                return wm_data_type{&(m_ptr_ring->s_spo().get_wm()), range};
            } else if (is_variable_predicate(var)) {
                return wm_data_type{&(m_ptr_ring->p_spo().get_wm()), range};
            } else {
                return wm_data_type{&(m_ptr_ring->o_spo().get_wm()), range};
            }
        } else if (m_level == 1) {
            if (m_state[0] == cgd::rdf::s) {
                if (is_variable_predicate(var)) {
                    return wm_data_type{&(m_ptr_ring->p_ops().get_wm()), range};
                } else {
                    return wm_data_type{&(m_ptr_ring->o_spo().get_wm()), range};
                }
            } else if (m_state[0] == cgd::rdf::p) {
                if (is_variable_subject(var)) {
                    return wm_data_type{&(m_ptr_ring->s_spo().get_wm()), range};
                } else {
                    return wm_data_type{&(m_ptr_ring->o_ops().get_wm()), range};
                }
            } else {
                if (is_variable_subject(var)) {
                    return wm_data_type{&(m_ptr_ring->s_ops().get_wm()), range};
                } else {
                    return wm_data_type{&(m_ptr_ring->p_spo().get_wm()), range};
                }
            }
        } else {
            if (m_state[0] == cgd::rdf::s && m_state[1] == cgd::rdf::p) {
                return wm_data_type{&(m_ptr_ring->o_ops().get_wm()), range};
            } else if (m_state[0] == cgd::rdf::p && m_state[1] == cgd::rdf::s) {
                return wm_data_type{&(m_ptr_ring->o_spo().get_wm()), range};
            } else if (m_state[0] == cgd::rdf::p && m_state[1] == cgd::rdf::o) {
                return wm_data_type{&(m_ptr_ring->s_ops().get_wm()), range};
            } else if (m_state[0] == cgd::rdf::o && m_state[1] == cgd::rdf::p) {
                return wm_data_type{&(m_ptr_ring->s_spo().get_wm()), range};
            } else if (m_state[0] == cgd::rdf::o && m_state[1] == cgd::rdf::s) {
                return wm_data_type{&(m_ptr_ring->p_ops().get_wm()), range};
            } else {
                return wm_data_type{&(m_ptr_ring->p_spo().get_wm()), range};
            }
        }
    }

    inline wm_data_type try_get_wm_data(var_type var) requires (supports_byte_wm_intersect) {
        return get_wm_data(var);
    }

    template <class Callback>
    static bool for_each_wm_intersect(const wm_type* const* wms, const uint64_t* L, const uint64_t* R,
                                      size_t k, wm_intersect_workspace_type& ws, Callback&& cb)
        requires (supports_byte_wm_intersect) {
        return cgd::ring::for_each_wavelet_intersect(wms, L, R, k, ws, std::forward<Callback>(cb));
    }

    template <class Callback>
    static bool for_each_wm_intersect_with_ranks(const wm_type* const* wms, const uint64_t* L, const uint64_t* R,
                                                 size_t k, wm_intersect_workspace_type& ws, Callback&& cb)
        requires (supports_byte_wm_intersect) {
        return cgd::ring::for_each_wavelet_intersect_with_ranks(wms, L, R, k, ws, std::forward<Callback>(cb));
    }

    inline bool in_last_level() const {
        return m_level == 2;
    }

    inline size_type interval_length() const {
        return m_intervals[m_level].size();
    }

    inline size_type interval_length(var_type) const {
        return interval_length();
    }

    inline const bwt_interval& interval() const {
        return m_intervals[m_level];
    }

    std::vector<uint64_t> seek_all(var_type) {
        if (m_state[0] == cgd::rdf::s) {
            if (m_state[1] == cgd::rdf::p) {
                return m_ptr_ring->all_O_OPS_in_range(m_intervals[2]);
            } else {
                return m_ptr_ring->all_P_SPO_in_range(m_intervals[2]);
            }
        } else if (m_state[0] == cgd::rdf::p) {
            if (m_state[1] == cgd::rdf::s) {
                return m_ptr_ring->all_O_SPO_in_range(m_intervals[2]);
            } else {
                return m_ptr_ring->all_S_OPS_in_range(m_intervals[2]);
            }
        } else {
            if (m_state[1] == cgd::rdf::s) {
                return m_ptr_ring->all_P_OPS_in_range(m_intervals[2]);
            } else {
                return m_ptr_ring->all_S_SPO_in_range(m_intervals[2]);
            }
        }
    }

    template <class Callback>
    bool for_each_seek_all(var_type, Callback&& cb) {
        if (m_state[0] == cgd::rdf::s) {
            if (m_state[1] == cgd::rdf::p) {
                return m_ptr_ring->for_each_O_OPS_in_range(m_intervals[2], std::forward<Callback>(cb));
            } else {
                return m_ptr_ring->for_each_P_SPO_in_range(m_intervals[2], std::forward<Callback>(cb));
            }
        } else if (m_state[0] == cgd::rdf::p) {
            if (m_state[1] == cgd::rdf::s) {
                return m_ptr_ring->for_each_O_SPO_in_range(m_intervals[2], std::forward<Callback>(cb));
            } else {
                return m_ptr_ring->for_each_S_OPS_in_range(m_intervals[2], std::forward<Callback>(cb));
            }
        } else {
            if (m_state[1] == cgd::rdf::s) {
                return m_ptr_ring->for_each_P_OPS_in_range(m_intervals[2], std::forward<Callback>(cb));
            } else {
                return m_ptr_ring->for_each_S_SPO_in_range(m_intervals[2], std::forward<Callback>(cb));
            }
        }
    }

    value_type seek_last(var_type var) {
        sdsl::range_type range = {m_intervals[2].left(), m_intervals[2].right()};
        if (m_state[0] == cgd::rdf::s) {
            if (m_state[1] == cgd::rdf::p) {
                m_last_iterator = wt_iterator_type(&(m_ptr_ring->o_ops().get_wm()), range);
                return m_last_iterator.next();
            } else {
                m_last_iterator = wt_iterator_type(&(m_ptr_ring->p_spo().get_wm()), range);
                return m_last_iterator.next();
            }
        } else if (m_state[0] == cgd::rdf::p) {
            if (m_state[1] == cgd::rdf::s) {
                m_last_iterator = wt_iterator_type(&(m_ptr_ring->o_spo().get_wm()), range);
                return m_last_iterator.next();
            } else {
                m_last_iterator = wt_iterator_type(&(m_ptr_ring->s_ops().get_wm()), range);
                return m_last_iterator.next();
            }
        } else {
            if (m_state[1] == cgd::rdf::s) {
                m_last_iterator = wt_iterator_type(&(m_ptr_ring->p_ops().get_wm()), range);
                return m_last_iterator.next();
            } else {
                m_last_iterator = wt_iterator_type(&(m_ptr_ring->s_spo().get_wm()), range);
                return m_last_iterator.next();
            }
        }
    }

    value_type seek_last_next(var_type var) {
        return m_last_iterator.next();
    }
};

} // namespace ring

#endif // CGD_RING_QUERY_UNIDIRECTIONAL_ITERATOR_HPP
