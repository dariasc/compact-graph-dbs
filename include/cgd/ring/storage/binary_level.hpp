/*
 * binary_level.hpp
 *
 * Binary BitVector Rank & Select Support (POPCNT-based) with 512-bit superblocks.
 */

#ifndef CGD_RING_STORAGE_BINARY_LEVEL_HPP
#define CGD_RING_STORAGE_BINARY_LEVEL_HPP

#include <algorithm>
#include <cstdint>
#include <immintrin.h>
#include <vector>

#if (defined(__GNUC__) || defined(__clang__)) && !defined(CGD_NO_AVX2)
#pragma GCC target("avx2,bmi2")
#endif

namespace cgd::ring::detail {

inline uint64_t select_in_word64(uint64_t w, uint64_t r) {
#if defined(CGD_NO_AVX2)
    for (uint64_t k = 0; k < r; ++k) w &= w - 1;
    return static_cast<uint64_t>(__builtin_ctzll(w));
#else
    return static_cast<uint64_t>(__builtin_ctzll(_pdep_u64(1ULL << r, w)));
#endif
}

class BitVectorRank {
public:
    size_t n = 0;
    std::vector<uint64_t> bits;
    std::vector<uint64_t> superblocks; // 512 bits per superblock
    size_t zeros_count = 0;

    void build(const std::vector<uint8_t>& bit_data) {
        n = bit_data.size();
        size_t num_words = (n + 63) / 64;
        bits.assign(num_words, 0);
        size_t z = 0;
        for (size_t i = 0; i < n; ++i) {
            if (bit_data[i]) {
                bits[i / 64] |= (1ULL << (i % 64));
            } else {
                z++;
            }
        }
        zeros_count = z;

        size_t num_sb = (num_words + 7) / 8;
        superblocks.resize(num_sb + 1, 0);
        uint64_t cur = 0;
        for (size_t sb = 0; sb < num_sb; ++sb) {
            superblocks[sb] = cur;
            for (size_t w = sb * 8; w < std::min((sb + 1) * 8, num_words); ++w) {
                cur += _mm_popcnt_u64(bits[w]);
            }
        }
        superblocks[num_sb] = cur;
    }

    inline uint64_t rank1(size_t idx) const {
        if (__builtin_expect(idx == 0, 0)) return 0;
        if (__builtin_expect(idx > n, 0)) idx = n;
        size_t sb_idx = idx / 512;
        uint64_t res = superblocks[sb_idx];
        size_t word_start = sb_idx * 8;
        size_t target_word = idx / 64;
        for (size_t w = word_start; w < target_word; ++w) {
            res += _mm_popcnt_u64(bits[w]);
        }
        size_t rem = idx % 64;
        if (rem > 0) {
            res += _mm_popcnt_u64(bits[target_word] & ((1ULL << rem) - 1));
        }
        return res;
    }

    inline uint64_t rank0(size_t idx) const {
        return idx - rank1(idx);
    }

    inline bool get_bit(size_t idx) const {
        return (bits[idx / 64] >> (idx % 64)) & 1ULL;
    }

    inline bool access(size_t idx) const {
        return get_bit(idx);
    }

    inline size_t select1(size_t k) const {
        if (__builtin_expect(superblocks.empty() || k >= superblocks.back(), 0)) {
            return n;
        }

        size_t num_sb = superblocks.size() - 1;
        size_t sb = 0;
        if (__builtin_expect(num_sb <= 4, 0)) {
            size_t low = 0, high = num_sb - 1;
            while (low <= high) {
                size_t mid = low + (high - low) / 2;
                if (superblocks[mid] <= k) {
                    sb = mid;
                    low = mid + 1;
                } else {
                    if (mid == 0) break;
                    high = mid - 1;
                }
            }
        } else {
            uint64_t total = superblocks.back();
            uint64_t j = k + 1; // 1-indexed occurrence: 1 <= j <= total
            int64_t i = static_cast<int64_t>((static_cast<unsigned __int128>(j) * num_sb) / total);
            if (i >= static_cast<int64_t>(num_sb)) {
                i = num_sb - 1;
            }

            uint64_t pref = superblocks[i];
            int64_t d;
            uint64_t m;

            if (pref < j) {
                d = 1;
                while (i + d < static_cast<int64_t>(num_sb)) {
                    pref = superblocks[i + d];
                    if (pref >= j) break;
                    i += d;
                    d <<= 1;
                }
                d = std::min(static_cast<int64_t>(num_sb), i + d);
                while (i + 1 < d) {
                    m = (i + d) >> 1;
                    pref = superblocks[m];
                    if (pref < j) i = m;
                    else d = m;
                }
            } else {
                d = 1;
                while (i - d >= 0) {
                    pref = superblocks[i - d];
                    if (pref < j) break;
                    i -= d;
                    d <<= 1;
                }
                d = std::max<int64_t>(0, i - d);
                while (d + 1 < i) {
                    m = (i + d) >> 1;
                    pref = superblocks[m];
                    if (pref < j) d = m;
                    else i = m;
                }
                i--;
            }
            sb = static_cast<size_t>(i);
        }

        uint64_t cur = superblocks[sb];
        size_t num_words = bits.size();
        for (size_t w = sb * 8; w < std::min((sb + 1) * 8, num_words); ++w) {
            uint64_t pop = _mm_popcnt_u64(bits[w]);
            if (cur + pop > k) {
                uint64_t rem = k - cur;
                return w * 64 + select_in_word64(bits[w], rem);
            }
            cur += pop;
        }
        return n;
    }

    inline size_t select0(size_t k) const {
        if (__builtin_expect(superblocks.empty() || k >= zeros_count, 0)) {
            return n;
        }

        size_t num_sb = superblocks.size() - 1;
        size_t sb = 0;
        if (__builtin_expect(num_sb <= 4, 0)) {
            size_t low = 0, high = num_sb - 1;
            while (low <= high) {
                size_t mid = low + (high - low) / 2;
                size_t zeros_mid = mid * 512 - superblocks[mid];
                if (zeros_mid <= k) {
                    sb = mid;
                    low = mid + 1;
                } else {
                    if (mid == 0) break;
                    high = mid - 1;
                }
            }
        } else {
            uint64_t total = zeros_count;
            uint64_t j = k + 1; // 1-indexed occurrence: 1 <= j <= total
            int64_t i = static_cast<int64_t>((static_cast<unsigned __int128>(j) * num_sb) / total);
            if (i >= static_cast<int64_t>(num_sb)) {
                i = num_sb - 1;
            }

            auto get_zeros = [&](int64_t idx) -> uint64_t {
                return static_cast<uint64_t>(idx) * 512 - superblocks[idx];
            };

            uint64_t pref = get_zeros(i);
            int64_t d;
            uint64_t m;

            if (pref < j) {
                d = 1;
                while (i + d < static_cast<int64_t>(num_sb)) {
                    pref = get_zeros(i + d);
                    if (pref >= j) break;
                    i += d;
                    d <<= 1;
                }
                d = std::min(static_cast<int64_t>(num_sb), i + d);
                while (i + 1 < d) {
                    m = (i + d) >> 1;
                    pref = get_zeros(m);
                    if (pref < j) i = m;
                    else d = m;
                }
            } else {
                d = 1;
                while (i - d >= 0) {
                    pref = get_zeros(i - d);
                    if (pref < j) break;
                    i -= d;
                    d <<= 1;
                }
                d = std::max<int64_t>(0, i - d);
                while (d + 1 < i) {
                    m = (i + d) >> 1;
                    pref = get_zeros(m);
                    if (pref < j) d = m;
                    else i = m;
                }
                i--;
            }
            sb = static_cast<size_t>(i);
        }

        uint64_t cur = sb * 512 - superblocks[sb];
        size_t num_words = bits.size();
        for (size_t w = sb * 8; w < std::min((sb + 1) * 8, num_words); ++w) {
            uint64_t val = (w == num_words - 1 && (n % 64 != 0)) ? (bits[w] | (~0ULL << (n % 64))) : bits[w];
            uint64_t word_zeros = 64 - _mm_popcnt_u64(val);
            if (cur + word_zeros > k) {
                uint64_t rem = k - cur;
                uint64_t not_bits = ~val;
                return w * 64 + select_in_word64(not_bits, rem);
            }
            cur += word_zeros;
        }
        return n;
    }

    size_t space_bytes() const {
        return bits.size() * sizeof(uint64_t) + superblocks.size() * sizeof(uint64_t);
    }
};

} // namespace cgd::ring::detail

#endif // CGD_RING_STORAGE_BINARY_LEVEL_HPP
