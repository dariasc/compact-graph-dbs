/*
 * bitmasks.hpp
 * Nrgrep -- a fast and flexible pattern matching tool.
 * Copyright (C) 2000, 2001 Gonzalo Navarro
 *
 * This program is free software; you can redistribute it and/or modify it
 * under the terms of the GNU General Public License as published by the
 * Free Software Foundation; either version 2 of the License, or (at your
 * option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY
 * or FITNESS FOR A PARTICULAR PURPOSE. See the GNU General Public License for
 * more details.
 *
 * You should have received a copy of the GNU General Public License along
 * with this program. If not, see <https://www.gnu.org/licenses/>.
 */

#ifndef RPQ_DETAIL_NRGREP_BITMASKS_HPP
#define RPQ_DETAIL_NRGREP_BITMASKS_HPP

#include <cstddef>
#include <cstdint>

namespace cgd::rpq {
namespace detail {
namespace nrgrep {

using mask = std::uint64_t;

using boolean = int;

static constexpr mask ONE = 1;
static constexpr mask ZEROS = 0;
static constexpr mask ONES = ~mask{0};

static constexpr int W = 8 * static_cast<int>(sizeof(mask));
static_assert(W == 64, "the RPQ transition tables require 64-bit masks");

// Multiword masks extend the normal operations. Their length is measured in bits.
using Mask = mask*;
constexpr std::size_t maskSize(int length) {
    return static_cast<std::size_t>((length + W - 1) / W);
}

// Mutating operations apply the requested operation to `m` and return it.
Mask createMask(int l);
Mask createMasks(int num, int l);
Mask COPY(Mask m, Mask m1, int l);
Mask ZERO(Mask m, int l);
Mask OR(Mask m, Mask m1, int l);
Mask AND(Mask m, Mask m1, int l);
Mask NOT(Mask m, int l);
Mask SET(Mask m, int i);
Mask CLEAR(Mask m, int i);
mask SLICE(Mask m, int from, int len);
boolean EQUAL(Mask m1, Mask m2, int l);
boolean ISSET(Mask m, int i);
boolean ISZERO(Mask m, int l);
int ONEBITS(Mask m, int l);

} // namespace nrgrep
} // namespace detail
} // namespace rpq

#endif // RPQ_DETAIL_NRGREP_BITMASKS_HPP
