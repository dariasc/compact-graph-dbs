/*
 * regular.cpp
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

#include "regular.hpp"

#include <cstdlib>
#include <cstring>

namespace cgd::rpq {
namespace detail {
namespace nrgrep {

// Compute the number of bits needed to hold the regular expression.
void regularLength(Tree* e, int* L) {
    if (*L == 0)
        *L = 1;
    switch (e->type) {
    case STR:
        if (!e->eps)
            e->pos = (*L)++;
        break;
    case CONC:
    case OOR:
        regularLength(e->e1, L);
        regularLength(e->e2, L);
        break;
    case PLUS:
    case STAR:
    case QUESTION:
        regularLength(e->e1, L);
        break;
    }
}

// Compute `firstPos` and `lastPos`, the initial and final positions.
static void firstLast(Tree* e, int L) {
    switch (e->type) {
    case STR:
        e->firstPos = ZERO(createMask(L), L);
        if (!e->eps)
            e->firstPos = SET(e->firstPos, e->pos);
        e->lastPos = COPY(createMask(L), e->firstPos, L);
        break;
    case STAR:
    case PLUS:
    case QUESTION:
        firstLast(e->e1, L);
        e->firstPos = COPY(createMask(L), e->e1->firstPos, L);
        e->lastPos = COPY(createMask(L), e->e1->lastPos, L);
        break;
    case OOR:
        firstLast(e->e1, L);
        firstLast(e->e2, L);
        e->firstPos = OR(COPY(createMask(L), e->e1->firstPos, L), e->e2->firstPos, L);
        e->lastPos = OR(COPY(createMask(L), e->e1->lastPos, L), e->e2->lastPos, L);
        break;
    case CONC:
        firstLast(e->e1, L);
        firstLast(e->e2, L);
        if (e->e1->eps)
            e->firstPos = OR(COPY(createMask(L), e->e1->firstPos, L), e->e2->firstPos, L);
        else
            e->firstPos = COPY(createMask(L), e->e1->firstPos, L);
        if (e->e2->eps)
            e->lastPos = OR(COPY(createMask(L), e->e1->lastPos, L), e->e2->lastPos, L);
        else
            e->lastPos = COPY(createMask(L), e->e2->lastPos, L);
        break;
    }
}

// Compute the follow set for a position, i.e. the states that can follow it.
static Mask follow(Tree* e, int pos, int L) {
    Mask tmp1, tmp2;
    switch (e->type) {
    case STR:
        return ZERO(createMask(L), L);
        break;
    case STAR:
    case PLUS:
        if (ISSET(e->e1->lastPos, pos))
            return OR(follow(e->e1, pos, L), e->e1->firstPos, L);
        else
            return follow(e->e1, pos, L);
        break;
    case QUESTION:
        return follow(e->e1, pos, L);
        break;
    case OOR:
        if (ISSET(e->e1->maskPos, pos)) {
            if (ISSET(e->e2->maskPos, pos)) {
                tmp1 = follow(e->e1, pos, L);
                tmp2 = follow(e->e2, pos, L);
                OR(tmp1, tmp2, L);
                free(tmp2);
                return tmp1;
            } else
                return follow(e->e1, pos, L);
        } else {
            if (ISSET(e->e2->maskPos, pos))
                return follow(e->e2, pos, L);
            else
                return ZERO(createMask(L), L);
        }
        break;
    case CONC:
        tmp1 = createMask(L);
        if (ISSET(e->e1->lastPos, pos))
            COPY(tmp1, e->e2->firstPos, L);
        else
            ZERO(tmp1, L);
        if (ISSET(e->e1->maskPos, pos)) {
            if (ISSET(e->e2->maskPos, pos)) {
                tmp2 = follow(e->e1, pos, L);
                OR(tmp1, tmp2, L);
                free(tmp2);
                tmp2 = follow(e->e2, pos, L);
                OR(tmp1, tmp2, L);
                free(tmp2);
                return tmp1;
            } else {
                tmp2 = follow(e->e1, pos, L);
                OR(tmp1, tmp2, L);
                free(tmp2);
                return tmp1;
            }
        } else {
            if (ISSET(e->e2->maskPos, pos)) {
                tmp2 = follow(e->e2, pos, L);
                OR(tmp1, tmp2, L);
                free(tmp2);
                return tmp1;
            } else
                return tmp1;
        }
        break;
    }

    __builtin_unreachable();
}

// Fill the preallocated mask tables and transitions for `pat`.
//
// `trans` is allocated here. `initial` and `final` are preallocated by the
// caller.
void regularLoadMasks(const char* pat, int m, int L, Tree* e, Tree** pos, Mask* B, Mask** trans, Mask initial,
                      Mask final) {
    int i;

    // Compute the B, S, and A tables.
    i = 0;
    while (i < m)
        if (pos[i])
            getAclass(pat, &i, B, pos[i]->pos);
        else
            i++;
    // Compute `maskPos`.
    setMaskPos(e, L);
    // Compute `firstPos` and `lastPos`.
    firstLast(e, L);

    // Set the initial and final states.
    SET(ZERO(initial, L), 0);
    COPY(final, e->lastPos, L);

    // If the expression admits the empty string, the initial states are also final.
    if (e->eps)
        OR(final, initial, L);

    // Allocate the transitions.
    *trans = (mask**)malloc(L * sizeof(Mask*));
    (*trans)[0] = createMasks(L, m);
    for (i = 1; i < L; i++) {
        (*trans)[i] = (*trans)[0] + i * maskSize(m);
        ZERO((*trans)[i], m);
    }

    // Load the transitions. This is the follow set, except that the initial
    // state uses `first`.
    for (i = 0; i < L; i++) {
        if (i == 0)
            COPY((*trans)[i], e->firstPos, L);
        else {
            Mask tmp = follow(e, i, L);
            COPY((*trans)[i], tmp, L);
            free(tmp);
        }
    }
}

// Reverse the NFA arrows and swap the initial and final states.
void regularReverseArrows(Mask* trans, int m, Mask initial, Mask final, Mask** rtrans, Mask* rinitial, Mask* rfinal) {
    int i, j;
    *rinitial = COPY(createMask(m), final, m);
    *rfinal = COPY(createMask(m), initial, m);
    *rtrans = (mask**)malloc(m * sizeof(Mask*));
    (*rtrans)[0] = createMasks(m, m);
    for (i = 0; i < m; i++) {
        (*rtrans)[i] = (*rtrans)[0] + i * maskSize(m);
        ZERO((*rtrans)[i], m);
    }
    for (i = 0; i < m; i++)
        for (j = 0; j < m; j++)
            if (ISSET(trans[i], j))
                SET((*rtrans)[j], i);
}

// Build a deterministic transition table for `trans`.
//
// The table can handle multiword masks, but remains compatible with monoword
// usage. The NFA is built so that each slice stays inside a single word.
void regularMakeDet(int width, Mask* trans, int m, Mask*** dtrans) {
    int slices;
    int i, f, w, b;
    mask j, m1, m2;
    int dm = 1 << width;
    slices = (m + width - 1) / width;
    // Allocate and structure the memory.
    *dtrans = (mask***)malloc(slices * sizeof(Mask**));
    (*dtrans)[0] = (mask**)malloc(slices * dm * sizeof(Mask*));
    for (i = 1; i < slices; i++)
        (*dtrans)[i] = (*dtrans)[0] + i * dm;
    (*dtrans)[0][0] = createMasks(slices * dm, m);
    for (i = 0; i < slices; i++) {
        (*dtrans)[i][0] = (*dtrans)[0][0] + i * dm * maskSize(m);
        for (j = 1; j < static_cast<mask>(dm); j++)
            (*dtrans)[i][j] = (*dtrans)[i][0] + j * maskSize(m);
    }
    // Fill the table from the NFA.
    f = 0;
    for (i = 0; i < slices; i++) {
        w = (i < slices - 1) ? width : m - f;
        ZERO((*dtrans)[i][0], m);
        for (b = 0; b < w; b++) {
            if (b + 1 < W) {
                m1 = ~(1 << b);
                m2 = 1 << (b + 1);
                for (j = 1 << b; j < m2; j++) {
                    COPY((*dtrans)[i][j], (*dtrans)[i][j & m1], m);
                    OR((*dtrans)[i][j], trans[f + b], m);
                }
            } else {
                m1 = ~(1 << b);
                for (j = 1 << b; j != 0; j++) {
                    COPY((*dtrans)[i][j], (*dtrans)[i][j & m1], m);
                    OR((*dtrans)[i][j], trans[f + b], m);
                }
            }
        }
        f += width;
    }
}

// Same as `regularMakeDet`, but using simple masks.
void regularMakeDet1(int width, Mask* trans, int m, mask*** dtrans) {
    int slices;
    int i, f, w, b;
    mask j, m1, m2;
    int dm = 1 << width;
    slices = (m + width - 1) / width;
    // Allocate and structure the memory.
    *dtrans = (mask**)malloc(slices * sizeof(mask**));
    (*dtrans)[0] = (mask*)malloc(slices * dm * sizeof(mask));
    for (i = 1; i < slices; i++)
        (*dtrans)[i] = (*dtrans)[0] + i * dm;
    // Fill the table from the NFA.
    f = 0;
    for (i = 0; i < slices; i++) {
        w = (i < slices - 1) ? width : m - f;
        (*dtrans)[i][0] = ZEROS;
        for (b = 0; b < w; b++) {
            if (b + 1 < W) {
                m1 = ~(1 << b);
                m2 = 1 << (b + 1);
                for (j = 1 << b; j < m2; j++)
                    (*dtrans)[i][j] = (*dtrans)[i][j & m1] | *(trans[f + b]);
            } else {
                m1 = ~(1 << b);
                for (j = 1 << b; j != 0; j++)
                    (*dtrans)[i][j] = (*dtrans)[i][j & m1] | *(trans[f + b]);
            }
        }
        f += width;
    }
}

regularData* regularPreproc(const char* pat, Tree* tree, Tree** pos) {
    regularData* P = (regularData*)malloc(sizeof(regularData));
    int slices, i, j, c;
    // Nondeterministic transitions.
    Mask *trans, *rtrans;

    // Allocate and load the masks.

    P->m = 0;
    regularLength(tree, &P->m);
    P->initial = createMask(P->m);
    P->final = createMask(P->m);
    P->B[0] = createMasks(SIGMA, P->m);
    for (c = 0; c < SIGMA; c++) {
        P->B[c] = ZERO(P->B[0] + c * maskSize(P->m), P->m);
    }

    regularLoadMasks(pat, strlen(pat), P->m, tree, pos, P->B, &trans, P->initial, P->final);

    // Make `rtrans` the reverse of `trans` in O(m^2/w + m^2) time.

    rtrans = (mask**)malloc(P->m * sizeof(Mask));
    rtrans[0] = createMasks(P->m, P->m);
    for (i = 0; i < P->m; i++)
        rtrans[i] = ZERO(rtrans[0] + i * maskSize(P->m), P->m);
    for (i = 0; i < P->m; i++)
        for (j = 0; j < P->m; j++)
            if (ISSET(trans[i], j))
                SET(rtrans[j], i);

    // Create the verification automata.
    slices = (P->m + deterministic_table_width - 1) / deterministic_table_width;
    P->slices = slices;
    P->width = (P->m + slices - 1) / slices;
    regularMakeDet(P->width, trans, P->m, &P->fwdTrans);
    regularMakeDet(P->width, rtrans, P->m, &P->bwdTrans);

    free(trans[0]);
    free(trans);
    free(rtrans[0]);
    free(rtrans);
    P->V1 = createMask(P->m);
    return P;
}

// Release the preprocessing data.
void regularFree(regularData* P) {
    free(P->B[0]);
    free(P->fwdTrans[0][0]);
    free(P->fwdTrans[0]);
    free(P->fwdTrans);
    free(P->initial);
    free(P->final);
    free(P->bwdTrans[0][0]);
    free(P->bwdTrans[0]);
    free(P->bwdTrans);
    free(P->V1);
    free(P);
}

} // namespace nrgrep
} // namespace detail
} // namespace rpq
