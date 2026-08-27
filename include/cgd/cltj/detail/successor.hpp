/*
BSD 2-Clause License

Copyright (c) 2018, Adrián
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

#ifndef CGD_CLTJ_DETAIL_SUCCESSOR_HPP
#define CGD_CLTJ_DETAIL_SUCCESSOR_HPP

#include <cstdint>
#include <cgd/core/math.hpp>
#include <sdsl/vectors.hpp>

namespace cgd::cltj::detail {

template <uint8_t t_b = 1> class succ_support_v {
  private:
    static_assert(t_b == 1u or t_b == 0u, "succ_support_v: bit pattern must be `0`or `1`");

  public:
    typedef sdsl::bit_vector bit_vector_type;
    typedef sdsl::int_vector_size_type size_type;
    enum { bit_pat = t_b };

  private:
    static constexpr size_type bits_per_word = 64;
    static constexpr size_type bits_per_super_block = 4096;

    const sdsl::bit_vector* m_v = nullptr; // pointer to the supported bit_vector
    sdsl::int_vector<64> m_super_blocks;   // super blocks
    sdsl::int_vector<16> m_basic_blocks;   // basic blocks

  public:
    succ_support_v() = default;

    succ_support_v(const sdsl::bit_vector* v) {
        set_vector(v);
        if (v == nullptr || v->empty()) {
            m_basic_blocks = sdsl::int_vector<16>(1, 0);
            m_super_blocks = sdsl::int_vector<64>(1, 0);
            return;
        }
        size_type super_block_size = ::cgd::util::math::ceil_div(v->capacity(), bits_per_super_block);
        size_type basic_block_size = ::cgd::util::math::ceil_div(v->capacity(), bits_per_word);
        m_super_blocks.resize(super_block_size);
        m_basic_blocks.resize(basic_block_size);
        size_type i;
        size_type succ = v->size();
        const uint64_t* data = m_v->data();
        m_super_blocks[super_block_size - 1] = 0;
        m_basic_blocks[basic_block_size - 1] = 0;
        for (i = basic_block_size - 1; i > 0; i--) {
            uint64_t d = (t_b) ? sdsl::bits::rev(data[i]) : sdsl::bits::rev(~data[i]);
            if (d) {
                succ = i * bits_per_word + (bits_per_word - 1) - sdsl::bits::hi(d);
            }
            size_type bb_value = (size_type)std::min(succ - (i * bits_per_word - 1), bits_per_super_block);

            m_basic_blocks[i - 1] = bb_value;
            if (i % bits_per_word == 0 && (i / bits_per_word) > 0) {
                m_super_blocks[(i / bits_per_word) - 1] = succ;
            }
        }
    }

    uint64_t clear(const uint64_t bits, size_type idx) const {
        return (bits << idx) >> idx;
    }

    uint64_t clear_rev(const uint64_t bits, size_type idx) const {
        return (bits >> idx) << idx;
    }

    uint64_t succ(const size_type idx) const;

    inline uint64_t operator()(const size_type idx) const {
        return succ(idx);
    }

    size_type size() const {
        return m_v->size();
    }

    void set_vector(const sdsl::bit_vector* v = nullptr) {
        m_v = v;
    }

    void swap(succ_support_v& ps) {
        if (this != &ps) {
            m_basic_blocks.swap(ps.m_basic_blocks);
            m_super_blocks.swap(ps.m_super_blocks);
        }
    }

    size_type serialize(std::ostream& out, sdsl::structure_tree_node* v = nullptr, std::string name = "") const {
        size_type written_bytes = 0;
        sdsl::structure_tree_node* child = sdsl::structure_tree::add_child(v, name, sdsl::util::class_name(*this));
        written_bytes += m_basic_blocks.serialize(out, child, "basic_blocks");
        written_bytes += m_super_blocks.serialize(out, child, "super_blocks");
        sdsl::structure_tree::add_size(child, written_bytes);
        return written_bytes;
    }

    void load(std::istream& in, const sdsl::bit_vector* v = nullptr) {
        set_vector(v);
        m_basic_blocks.load(in);
        m_super_blocks.load(in);
    }
};

template <uint8_t t_b> inline uint64_t succ_support_v<t_b>::succ(const size_type idx) const {
    if (idx == m_v->size())
        return m_v->size();
    const uint64_t* data = m_v->data();
    uint64_t b_block_idx = (idx >> 6);
    uint64_t b_clear = clear_rev(data[b_block_idx], (idx & (bits_per_word - 1)));
    if (b_clear) {
        return (b_block_idx << 6) + sdsl::bits::lo(b_clear);
    } else if (b_block_idx == m_basic_blocks.size() - 1) {
        return m_v->size();
    } else if (m_basic_blocks[b_block_idx] < bits_per_super_block) {
        return (b_block_idx + 1) * bits_per_word - 1 + m_basic_blocks[b_block_idx];
    } else {
        return m_super_blocks[(idx >> 12)];
    }
}

template <> inline uint64_t succ_support_v<0>::succ(const size_type idx) const {
    const uint64_t* data = m_v->data();
    uint64_t b_block_idx = (idx >> 6);
    uint64_t b_clear = clear_rev(~data[b_block_idx], (idx & (bits_per_word - 1)));
    if (b_clear) {
        return (b_block_idx << 6) + sdsl::bits::lo(b_clear);
    } else if (b_block_idx == m_basic_blocks.size() - 1) {
        return m_v->size();
    } else if (m_basic_blocks[b_block_idx] < bits_per_super_block) {
        return (b_block_idx + 1) * bits_per_word - 1 + m_basic_blocks[b_block_idx];
    } else {
        return m_super_blocks[(idx >> 12)];
    }
}

} // namespace cds

#endif // CGD_CLTJ_DETAIL_SUCCESSOR_HPP
