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

#include <algorithm>
#include <array>
#include <stack>
#include <utility>
#include <vector>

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

template <size_t B_SIZE, template <size_t, size_t> class ByteRank> class byte_wm;
template <size_t B_SIZE, template <size_t, size_t> class ByteRank> class hybrid_wm;

template <size_t B_SIZE, template <size_t, size_t> class ByteRank>
class wavelet_range_iterator<byte_wm<B_SIZE, ByteRank>> {
  public:
    typedef byte_wm<B_SIZE, ByteRank> wt_type;
    typedef typename wt_type::size_type size_type;
    typedef typename wt_type::value_type value_type;

  private:
    struct frame {
        int d;
        size_type l;
        size_type r;
        value_type prefix;
        uint64_t present[4];
        int word_idx;
    };

    const wt_type* m_wt_ptr = nullptr;
    std::array<frame, 8> m_stack;
    int m_sp = 0;

    void push_node(int d, size_type l, size_type r, value_type prefix) {
        if (l > r) return;
        frame& f = m_stack[m_sp++];
        f.d = d;
        f.l = l;
        f.r = r;
        f.prefix = prefix;
        f.word_idx = 0;
        m_wt_ptr->byte_levels[d].index.collect_present_bytes(l, r, f.present);
    }

  public:
    wavelet_range_iterator() = default;

    wavelet_range_iterator(const wt_type* wt_ptr, const sdsl::range_type& range) : m_wt_ptr(wt_ptr) {
        if (m_wt_ptr && !m_wt_ptr->empty() && range[0] <= range[1] && range[0] < m_wt_ptr->size()) {
            size_type r = std::min<size_type>(range[1], m_wt_ptr->size() - 1);
            push_node(0, range[0], r, 0);
        }
    }

    value_type next() {
        while (m_sp > 0) {
            frame& f = m_stack[m_sp - 1];
            while (f.word_idx < 4 && f.present[f.word_idx] == 0) {
                ++f.word_idx;
            }
            if (f.word_idx == 4) {
                --m_sp;
                continue;
            }
            uint64_t& mask = f.present[f.word_idx];
            int bit = __builtin_ctzll(mask);
            uint8_t b = static_cast<uint8_t>(f.word_idx * 64 + bit);
            mask &= mask - 1;

            value_type next_prefix = (f.prefix << 8) | b;
            if (f.d + 1 == static_cast<int>(m_wt_ptr->total_levels)) {
                return next_prefix;
            }
            const auto& lvl = m_wt_ptr->byte_levels[f.d];
            auto [rl, rr] = lvl.index.rank_pair(b, f.l, f.r + 1);
            push_node(f.d + 1, lvl.C[b] + rl, lvl.C[b] + rr - 1, next_prefix);
        }
        return 0;
    }
};

template <size_t B_SIZE, template <size_t, size_t> class ByteRank>
class wavelet_range_iterator<hybrid_wm<B_SIZE, ByteRank>> {
  public:
    typedef hybrid_wm<B_SIZE, ByteRank> wt_type;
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
