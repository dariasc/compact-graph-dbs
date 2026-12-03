/*
 * basics.hpp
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

#ifndef RPQ_DETAIL_NRGREP_BASICS_HPP
#define RPQ_DETAIL_NRGREP_BASICS_HPP

namespace cgd::rpq {
namespace detail {
namespace nrgrep {

using boolean = int;
using nfa_byte = unsigned char;

// Size of the alphabet accepted by the original nrgrep automaton.
static constexpr int SIGMA = 64;
static constexpr int deterministic_table_width = 16;

} // namespace nrgrep
} // namespace detail
} // namespace rpq

#endif // RPQ_DETAIL_NRGREP_BASICS_HPP
