#ifndef CGD_CLTJ_DETAIL_COMPACT_UNPACK_HPP
#define CGD_CLTJ_DETAIL_COMPACT_UNPACK_HPP

#include <cstdint>
#include <type_traits>
#include <utility>
#include <immintrin.h>
#include <sdsl/int_vector.hpp>

namespace cgd::cltj::detail {

// Invokes callback and stops early if a boolean callback returns false
template <class Callback>
inline bool invoke_child_cb(Callback& cb, uint32_t val) {
    if constexpr (std::is_void_v<std::invoke_result_t<Callback, uint32_t>>) {
        cb(val);
        return true;
    } else {
        return static_cast<bool>(cb(val));
    }
}

// Reads an integer of width <= 32 bits from an unaligned byte position
inline uint32_t get_int_unaligned(const uint8_t* byte_ptr, uint8_t width, uint64_t mask, uint64_t idx) {
    const uint64_t p = idx * width;
    const uint64_t w = *reinterpret_cast<const uint64_t*>(byte_ptr + (p >> 3));
    return static_cast<uint32_t>((w >> (p & 7)) & mask);
}

// Unrolls 4 values per iteration for arbitrary non-aligned bit-widths
template <class Callback>
inline bool for_each_child_generic(const sdsl::int_vector<>& seq, uint64_t beg, uint64_t cnt, Callback&& cb) {
    const uint8_t* byte_ptr = reinterpret_cast<const uint8_t*>(seq.data());
    const uint8_t width = seq.width();
    const uint64_t mask = (1ULL << width) - 1ULL;
    uint64_t i = 0;

    for (; i + 4 <= cnt; i += 4) {
        const uint64_t p0 = (beg + i + 0) * width;
        const uint64_t p1 = (beg + i + 1) * width;
        const uint64_t p2 = (beg + i + 2) * width;
        const uint64_t p3 = (beg + i + 3) * width;

        const uint64_t w0 = *reinterpret_cast<const uint64_t*>(byte_ptr + (p0 >> 3));
        const uint64_t w1 = *reinterpret_cast<const uint64_t*>(byte_ptr + (p1 >> 3));
        const uint64_t w2 = *reinterpret_cast<const uint64_t*>(byte_ptr + (p2 >> 3));
        const uint64_t w3 = *reinterpret_cast<const uint64_t*>(byte_ptr + (p3 >> 3));

        if (!invoke_child_cb(cb, static_cast<uint32_t>((w0 >> (p0 & 7)) & mask))) return false;
        if (!invoke_child_cb(cb, static_cast<uint32_t>((w1 >> (p1 & 7)) & mask))) return false;
        if (!invoke_child_cb(cb, static_cast<uint32_t>((w2 >> (p2 & 7)) & mask))) return false;
        if (!invoke_child_cb(cb, static_cast<uint32_t>((w3 >> (p3 & 7)) & mask))) return false;
    }
    for (; i < cnt; ++i) {
        const uint64_t p = (beg + i) * width;
        const uint64_t w = *reinterpret_cast<const uint64_t*>(byte_ptr + (p >> 3));
        if (!invoke_child_cb(cb, static_cast<uint32_t>((w >> (p & 7)) & mask))) return false;
    }
    return true;
}

#if defined(__SSSE3__) || defined(__AVX2__)
// Fast path for 24-bit aligned elements using byte shuffle
template <class Callback>
inline bool for_each_child_24bit_simd(const sdsl::int_vector<>& seq, uint64_t beg, uint64_t cnt, Callback&& cb) {
    const uint8_t* byte_ptr = reinterpret_cast<const uint8_t*>(seq.data()) + beg * 3;
    const __m128i shuf_mask = _mm_setr_epi8(
        0, 1, 2, -1,
        3, 4, 5, -1,
        6, 7, 8, -1,
        9, 10, 11, -1
    );

    uint64_t i = 0;
    alignas(16) uint32_t buf[4];
    for (; i + 4 <= cnt; i += 4) {
        __m128i raw = _mm_loadu_si128(reinterpret_cast<const __m128i*>(byte_ptr));
        __m128i unpacked = _mm_shuffle_epi8(raw, shuf_mask);
        _mm_store_si128(reinterpret_cast<__m128i*>(buf), unpacked);
        if (!invoke_child_cb(cb, buf[0])) return false;
        if (!invoke_child_cb(cb, buf[1])) return false;
        if (!invoke_child_cb(cb, buf[2])) return false;
        if (!invoke_child_cb(cb, buf[3])) return false;
        byte_ptr += 12;
    }
    for (; i < cnt; ++i) {
        uint32_t val = static_cast<uint32_t>(byte_ptr[0]) |
                       (static_cast<uint32_t>(byte_ptr[1]) << 8) |
                       (static_cast<uint32_t>(byte_ptr[2]) << 16);
        if (!invoke_child_cb(cb, val)) return false;
        byte_ptr += 3;
    }
    return true;
}

// Fast path for 32-bit aligned elements
template <class Callback>
inline bool for_each_child_32bit_simd(const sdsl::int_vector<>& seq, uint64_t beg, uint64_t cnt, Callback&& cb) {
    const uint32_t* ptr = reinterpret_cast<const uint32_t*>(seq.data()) + beg;
    for (uint64_t i = 0; i < cnt; ++i) {
        if (!invoke_child_cb(cb, ptr[i])) return false;
    }
    return true;
}
#endif

// Dispatches to 24/32-bit fast paths or generic unaligned unpacking
template <class Callback>
inline bool for_each_child(const sdsl::int_vector<>& seq, uint64_t beg, uint64_t cnt, Callback&& cb) {
    const uint8_t width = seq.width();
#if defined(__SSSE3__) || defined(__AVX2__)
    if (width == 24) {
        return for_each_child_24bit_simd(seq, beg, cnt, std::forward<Callback>(cb));
    } else if (width == 32) {
        return for_each_child_32bit_simd(seq, beg, cnt, std::forward<Callback>(cb));
    }
#endif
    return for_each_child_generic(seq, beg, cnt, std::forward<Callback>(cb));
}

} // namespace cgd::cltj::detail

#endif // CGD_CLTJ_DETAIL_COMPACT_UNPACK_HPP
