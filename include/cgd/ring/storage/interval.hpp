/*
 * bwt_interval.hpp
 * Copyright (C) 2020 Adrián Gómez Brandón
 * Copyright (C) 2020 Adrián Soto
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

#ifndef CGD_RING_STORAGE_INTERVAL_HPP
#define CGD_RING_STORAGE_INTERVAL_HPP

#include <cgd/ring/storage/bwt.hpp>

namespace cgd::ring {
class bwt_interval {
    uint64_t l = 1;
    uint64_t r = 0;
    uint64_t cur_val = uint64_t(-1);
    uint64_t cur_rank = uint64_t(-1);

    struct leap_cache {
        uint64_t cached_ans = 0;
        const void* cached_bwt = nullptr;
        uint8_t seen_mask = 0;
        uint8_t present_valid = 0;
        uint64_t l_stack[8];
        uint64_t r_stack[8];
        uint64_t present_stack[8][4];

        leap_cache() noexcept = default;
        leap_cache(const leap_cache& o) noexcept
            : cached_ans(o.cached_ans), cached_bwt(o.cached_bwt),
              seen_mask(o.seen_mask), present_valid(o.present_valid) {
            if (cached_ans != 0) {
                for (int i = 0; i < 8; ++i) {
                    l_stack[i] = o.l_stack[i];
                    r_stack[i] = o.r_stack[i];
                    if ((present_valid >> i) & 1U) {
                        for (int w = 0; w < 4; ++w) present_stack[i][w] = o.present_stack[i][w];
                    }
                }
            }
        }
        leap_cache& operator=(const leap_cache& o) noexcept {
            cached_ans = o.cached_ans;
            cached_bwt = o.cached_bwt;
            seen_mask = o.seen_mask;
            present_valid = o.present_valid;
            if (cached_ans != 0) {
                for (int i = 0; i < 8; ++i) {
                    l_stack[i] = o.l_stack[i];
                    r_stack[i] = o.r_stack[i];
                    if ((present_valid >> i) & 1U) {
                        for (int w = 0; w < 4; ++w) present_stack[i][w] = o.present_stack[i][w];
                    }
                }
            }
            return *this;
        }
    };
    leap_cache cache;

  public:
    bwt_interval() = default;

    bwt_interval(uint64_t l, uint64_t r) : l(l), r(r) {}

    template <class Bwt> uint64_t begin(Bwt& B) {
        if constexpr (requires { B.min_in_range(l, r, cache); }) {
            cache.cached_bwt = static_cast<const void*>(&B);
            return B.min_in_range(l, r, cache);
        } else {
            return B.min_in_range(l, r);
        }
    }

    template <class Bwt> uint64_t next_value(uint64_t val, Bwt& B) {
        if constexpr (requires { B.range_next_value(val, l, r, cache); }) {
            if (cache.cached_bwt != static_cast<const void*>(&B)) {
                cache.cached_ans = 0;
                cache.cached_bwt = static_cast<const void*>(&B);
            }
            return B.range_next_value(val, l, r, cache);
        } else {
            return B.range_next_value(val, l, r);
        }
    }

    template <class Bwt> std::pair<uint64_t, uint64_t> backward_step(uint64_t val, const Bwt& B) const {
        if constexpr (requires { B.backward_step(l, r, val, cache); }) {
            if (cache.cached_bwt == static_cast<const void*>(&B)) {
                return B.backward_step(l, r, val, cache);
            }
            return B.backward_step(l, r, val);
        } else {
            return B.backward_step(l, r, val);
        }
    }

    template <class Bwt> bool contains(uint64_t val, const Bwt& B) const {
        return B.range_contains(val, l, r);
    }

    inline uint64_t end() {
        return 0;
    }

    inline uint64_t get_cur_value() {
        return cur_val;
    }

    inline std::pair<uint64_t, uint64_t> get_stored_values() {
        return std::pair<uint64_t, uint64_t>(cur_val, cur_rank);
    }

    inline void set_stored_values(uint64_t _cur_val, uint64_t _r) {
        cur_val = _cur_val;
        cur_rank = _r;
    }

    inline uint64_t left() const {
        return l;
    }

    inline uint64_t right() const {
        return r;
    }

    inline bool empty() const {
        return l > r;
    }

    inline uint64_t size() const {
        return empty() ? 0 : r - l + 1;
    }
};

} // namespace ring

#endif // CGD_RING_STORAGE_INTERVAL_HPP
