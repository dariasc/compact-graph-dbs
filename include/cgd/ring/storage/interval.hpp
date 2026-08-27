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

  public:
    bwt_interval() = default;

    bwt_interval(uint64_t l, uint64_t r) : l(l), r(r) {}

    template <class Bwt> uint64_t begin(Bwt& B) {
        return B.min_in_range(l, r);
    }

    template <class Bwt> uint64_t next_value(uint64_t val, Bwt& B) {
        return B.range_next_value(val, l, r);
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
