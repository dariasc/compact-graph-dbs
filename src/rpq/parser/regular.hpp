/*
 * regular.hpp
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

#ifndef RPQ_DETAIL_NRGREP_REGULAR_HPP
#define RPQ_DETAIL_NRGREP_REGULAR_HPP

#include "basics.hpp"
#include "bitmasks.hpp"
#include "parser.hpp"

namespace cgd::rpq {
namespace detail {
namespace nrgrep {

struct regularData {
    // Number of states, and of the filtering automaton.
    int m;

    // Width of the verification automaton.
    int width;
    // Number of slices in the verification automaton.
    int slices;
    // Initial and final states of the forward automaton.
    Mask initial, final;

    // Deterministic forward verification automaton.
    Mask** fwdTrans;
    // Deterministic backward verification automaton.
    Mask** bwdTrans;
    // Verification masks.
    Mask B[SIGMA];
    // Scratch space for verification.
    Mask V1;
};

// Build the preprocessing data used to search the pattern.
regularData* regularPreproc(const char* pat, Tree* tree, Tree** pos);

// Release the preprocessing data.
void regularFree(regularData* P);

// Compute the number of bits needed to hold the regular expression.
void regularLength(Tree* e, int* L);

// Reverse the NFA arrows and swap the initial and final states.
void regularReverseArrows(Mask* trans, int m, Mask initial, Mask final, Mask** rtrans, Mask* rinitial, Mask* rfinal);

// Build a deterministic transition table for `trans`.
//
// The table can handle multiword masks, but it is also compatible with
// monoword usage. The NFA is built so that each slice stays inside a single
// word.
void regularMakeDet(int width, Mask* trans, int m, Mask*** dtrans);

// Same as `regularMakeDet`, but using simple masks.
void regularMakeDet1(int width, Mask* trans, int m, mask*** dtrans);

// Fill the preallocated mask tables and the automaton transitions for `pat`.
//
// `trans` is allocated by this function. `initial` and `final` are expected to
// be preallocated by the caller.
void regularLoadMasks(const char* pat, int m, int L, Tree* e, Tree** pos, Mask* B, Mask** trans, Mask initial,
                      Mask final);

} // namespace nrgrep
} // namespace detail
} // namespace rpq

#endif // RPQ_DETAIL_NRGREP_REGULAR_HPP
