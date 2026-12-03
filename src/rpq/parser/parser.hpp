/*
 * parser.hpp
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

#ifndef RPQ_DETAIL_NRGREP_PARSER_HPP
#define RPQ_DETAIL_NRGREP_PARSER_HPP

#include <string>

#include "basics.hpp"
#include "bitmasks.hpp"

namespace cgd::rpq {
namespace detail {
namespace nrgrep {

// Read one non-special character from the pattern.
//
// Returns `-1` on syntax errors such as an incomplete `\x` escape or a
// trailing backslash. Supported escapes are `\n`, `\t`, `\xXY`, and `\X` for
// a literal `X`.
int getAchar(const char* pat, int* i);

// Read a character class from `pat[i...]` and store it in `B[*]` column `l`.
//
// On return, `i` points to the next position to read. This is intended to be
// used on the positions marked by `parse`.
boolean getAclass(const char* pat, int* i, Mask* B, int l);

enum tree_node_type { STR, STAR, OOR, CONC, QUESTION, PLUS };

struct Tree {
    // Node type: STR, STAR, OOR, CONC, QUESTION, or PLUS.
    tree_node_type type;
    // Position in the bit mask for STR nodes.
    int pos;
    // Whether the subexpression recognizes epsilon.
    boolean eps;
    // Child subexpressions.
    Tree *e1, *e2;
    // Positions covered by the subexpression.
    Mask maskPos;
    // Initial positions of the subexpression.
    Mask firstPos;
    // Final positions of the subexpression.
    Mask lastPos;
};

// Parse the regular expression into a syntax tree.
//
// `pos` must have size `m`. On success, `pos[i]` points to the node where the
// class starting at `pat[i]` must be set. Returns `NULL` on syntax errors.
Tree* parse(const char* pat, int m, Tree** pos, bool simple = true);

// Compute the set of positions covered by a subexpression.
void setMaskPos(Tree* e, int L);

// Release a syntax tree allocated by `parse`.
void freeTree(Tree* e);

} // namespace nrgrep
} // namespace detail
} // namespace rpq

#endif // RPQ_DETAIL_NRGREP_PARSER_HPP
