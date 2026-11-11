/*
BSD 2-Clause License

Copyright (c) 2018, Adrián Gómez Brandón
All rights reserved.

Redistribution and use in source and binary forms, with or without
modification, are permitted provided that the following conditions are met:

* Redistributions of source code must retain the above copyright notice, this
  list of conditions and the following disclaimer.

* Redistributions in binary form must reproduce the above copyright notice,
  this list of conditions and the following disclaimer in the documentation
  and/or other materials provided with the distribution.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE
FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL
DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR
SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER
CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY,
OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
*/

#ifndef CGD_RING_QUERY_RANGE_ITERATOR_HPP
#define CGD_RING_QUERY_RANGE_ITERATOR_HPP

#include <sdsl/wt_helper.hpp>

#include <array>
#include <stack>
#include <utility>

namespace cgd::ring {

template <class wt_t> class wavelet_range_iterator {
  public:
    typedef wt_t wt_type;
    typedef typename wt_type::size_type size_type;
    typedef typename wt_type::value_type value_type;
    typedef typename wt_type::node_type node_type;
    typedef std::pair<node_type, sdsl::range_type> pnvr_type;
    typedef std::stack<pnvr_type> stack_type;

  private:
    const wt_type* m_wt_ptr = nullptr;
    stack_type m_stack;

  public:
    wavelet_range_iterator() = default;

    wavelet_range_iterator(const wt_type* wt_ptr, const sdsl::range_type& range) {
        m_wt_ptr = wt_ptr;
        pnvr_type element{m_wt_ptr->root(), range};
        m_stack.emplace(element);
    }

    // Returns the next value in the wavelet-tree range.
    value_type next() {
        while (!m_stack.empty()) {
            const pnvr_type& x = m_stack.top();
            if (m_wt_ptr->is_leaf(x.first)) {
                auto r = value_type(x.first.sym);
                m_stack.pop();
                return r;
            } else {
                size_type rnk;
                std::array<sdsl::range_type, 2> child_ranges;
                auto child = m_wt_ptr->my_expand(x.first, x.second, child_ranges[0], child_ranges[1], rnk);
                m_stack.pop();
                if (!sdsl::empty(child_ranges[1])) {
                    m_stack.emplace(std::move(child[1]), child_ranges[1]);
                }
                if (!sdsl::empty(child_ranges[0])) {
                    m_stack.emplace(std::move(child[0]), child_ranges[0]);
                }
            }
        }
        return 0;
    }
};

template <size_t B_SIZE> class byte_wm;
template <size_t B_SIZE> class hybrid_wm;

template <size_t B_SIZE>
class wavelet_range_iterator<byte_wm<B_SIZE>> {
  public:
    typedef byte_wm<B_SIZE> wt_type;
    typedef typename wt_type::size_type size_type;
    typedef typename wt_type::value_type value_type;

  private:
    std::vector<value_type> m_values;
    size_t m_idx = 0;

  public:
    wavelet_range_iterator() = default;

    wavelet_range_iterator(const wt_type* wt_ptr, const sdsl::range_type& range) {
        if (wt_ptr && range[0] <= range[1]) {
            m_values = wt_ptr->all_values_in_range(range[0], range[1]);
        }
    }

    value_type next() {
        if (m_idx < m_values.size()) {
            return m_values[m_idx++];
        }
        return 0;
    }
};

template <size_t B_SIZE>
class wavelet_range_iterator<hybrid_wm<B_SIZE>> {
  public:
    typedef hybrid_wm<B_SIZE> wt_type;
    typedef typename wt_type::size_type size_type;
    typedef typename wt_type::value_type value_type;

  private:
    std::vector<value_type> m_values;
    size_t m_idx = 0;

  public:
    wavelet_range_iterator() = default;

    wavelet_range_iterator(const wt_type* wt_ptr, const sdsl::range_type& range) {
        if (wt_ptr && range[0] <= range[1]) {
            m_values = wt_ptr->all_values_in_range(range[0], range[1]);
        }
    }

    value_type next() {
        if (m_idx < m_values.size()) {
            return m_values[m_idx++];
        }
        return 0;
    }
};

} // namespace ring

#endif // CGD_RING_QUERY_RANGE_ITERATOR_HPP
