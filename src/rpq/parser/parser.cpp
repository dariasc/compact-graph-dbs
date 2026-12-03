/*
 * parser.cpp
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

#include "parser.hpp"

#include <cctype>
#include <cstdlib>

constexpr char Sep = '#';
constexpr char All = '.';
constexpr char OpenPar = '(';
constexpr char ClosePar = ')';
constexpr char Star = '*';
constexpr char Plus = '+';
constexpr char Question = '?';
constexpr char Or = '|';
constexpr char OpenBracket = '[';
constexpr char CloseBracket = ']';
constexpr char BackSlash = '\\';
constexpr char Dash = '-';
constexpr char Neg = '^';

namespace cgd::rpq {
namespace detail {
namespace nrgrep {

// Read one non-special character from the pattern.
//
// Returns `-1` on syntax errors such as an incomplete `\x` escape or a
// trailing backslash. Supported escapes are `\n`, `\t`, `\xXY`, and `\X` for
// a literal `X`.
int getAchar(const char* pat, int* i) {
    int c;
    if (pat[*i] == BackSlash) {
        (*i)++;
        if (pat[*i] == 'n')
            c = '\n';
        else if (pat[*i] == 't')
            c = '\t';
        else if (tolower(pat[*i]) == 'x') {
            (*i)++;
            if (isdigit(pat[*i]))
                c = pat[*i] - '0';
            else if (isxdigit(pat[*i]))
                c = (tolower(pat[*i]) - 'a') + 10;
            else
                return -1;
            (*i)++;
            c <<= 4;
            if (isdigit(pat[*i]))
                c += pat[*i] - '0';
            else if (isxdigit(pat[*i]))
                c += (tolower(pat[*i]) - 'a') + 10;
            else
                return -1;
        } else if (pat[*i])
            c = pat[*i];
        else
            return -1;
    } else
        c = pat[*i];
    (*i)++;
    return c;
}

// Read a character class from `pat[i...]` and store it in `B[*]` column `l`.
//
// The first character is expected to be a non-metacharacter. Returns `false`
// on syntax errors such as `getAchar` failures or a missing `]`. When `B` is
// `NULL`, this can also be used for syntax validation only.
//
// Syntax:
//   class -> [set*] or [^set*]
//   set   -> X-Y or X
//   X, Y  -> ., #, or getAchar
boolean getAclass(const char* pat, int* i, Mask* B, int l) {
    int c, c1, c2;
    boolean pos = true;
    switch (pat[*i]) {
    case OpenBracket: // A class is opened.
        (*i)++;
        if (pat[*i] == Neg) // Reverse its meaning.
        {
            if (B)
                for (c = 0; c < SIGMA; c++)
                    SET(B[c], l);
            pos = false;
            (*i)++;
        }
        while (pat[*i] && (pat[*i] != CloseBracket)) {
            c1 = getAchar(pat, i);
            if (c1 == -1)
                return false;
            if ((pat[*i] == Dash) && pat[*i + 1] && (pat[*i + 1] != CloseBracket)) {
                (*i)++;
                c2 = getAchar(pat, i);
                if (c2 == -1)
                    return false;
            } else
                c2 = c1;
            if (B)
                for (c = c1; c <= c2; c++) {
                    if (pos)
                        SET(B[c], l);
                    else
                        CLEAR(B[c], l);
                }
        }
        if (!pat[*i])
            return false; // Missing `]`.
        (*i)++;
        break;
    case All: // A class containing everything.
        if (B)
            for (c = 0; c < SIGMA; c++)
                SET(B[c], l);
        (*i)++;
        break;
    case Sep: // A class containing separators.
        if (B)
            for (c = 0; c < SIGMA; c++)
                if (!isalnum(c))
                    SET(B[c], l);
        (*i)++;
        break;
    case OpenPar:
    case ClosePar:
    case Or:
    case Question:
    case Star:
    case Plus:
        // Reject higher-level constructions.
        return false;
        break;
    default: // A plain letter or escape code.
        c = getAchar(pat, i);
        if (c == -1)
            return false;
        if (B)
            SET(B[c], l);
        break;
    }

    return true;
}

// Regular-expression syntax used by this parser:
//   inside a class `[...]`:
//     `^` at the beginning negates the class
//     `\c` takes character `c` literally
//     `\n`, `\t`, and `\xdd` are supported escapes
//   outside a class:
//     `<class>+`, `<class>?`, `<class>*`, `#`, and `.`
//   regular-expression constructs:
//     `(exp)`, `exp|exp`, `exp+`, `exp*`, `exp?`, and `exp exp`

// Release a syntax tree allocated by `parse`.
void freeTree(Tree* e) {
    if (e == NULL)
        return;
    free(e->maskPos);
    free(e->firstPos);
    free(e->lastPos);
    freeTree(e->e1);
    freeTree(e->e2);
    free(e);
}

static Tree* parseOr(const char* pat, int* i, Tree** pos);

// Parse one subexpression.
static Tree* parseOne(const char* pat, int* i, Tree** pos) {
    Tree* e;
    if (pat[*i] == OpenPar) {
        (*i)++;
        e = parseOr(pat, i, pos);
        if (e == NULL)
            return NULL;
        if (pat[*i] != ClosePar) {
            freeTree(e);
            return NULL;
        }
        (*i)++;
    } else {
        e = (Tree*)malloc(sizeof(Tree));
        e->type = STR;
        e->e1 = e->e2 = NULL;
        // This could be the empty string if a higher-level character follows.
        e->eps = !pat[*i] || (pat[*i] == ClosePar) || (pat[*i] == Star) || (pat[*i] == Plus) || (pat[*i] == Question) ||
                 (pat[*i] == Or);
        if (!e->eps) {
            pos[*i] = e;
            if (!getAclass(pat, i, NULL, 0)) {
                free(e);
                return NULL;
            }
        }
        e->maskPos = e->firstPos = e->lastPos = NULL;
    }
    return e;
}

// Parse one subexpression and any trailing `+`, `*`, or `?` closures.
static Tree* parseOneClosed(const char* pat, int* i, Tree** pos) {
    Tree *e, *e1;

    e = parseOne(pat, i, pos);
    if (e == NULL)
        return NULL;

    while (true)
        switch (pat[*i]) {
        case Plus:
            e1 = (Tree*)malloc(sizeof(Tree));
            e1->type = PLUS;
            e1->eps = e->eps;
            e1->e1 = e;
            e1->e2 = NULL;
            e = e1;
            e->maskPos = e->firstPos = e->lastPos = NULL;
            (*i)++;
            break;
        case Star:
            e1 = (Tree*)malloc(sizeof(Tree));
            e1->type = STAR;
            e1->eps = true;
            e1->e1 = e;
            e1->e2 = NULL;
            e = e1;
            e->maskPos = e->firstPos = e->lastPos = NULL;
            (*i)++;
            break;
        case Question: // The previous expression is optional.
            e1 = (Tree*)malloc(sizeof(Tree));
            e1->type = QUESTION;
            e1->eps = true;
            e1->e1 = e;
            e1->e2 = NULL;
            e = e1;
            e->maskPos = e->firstPos = e->lastPos = NULL;
            (*i)++;
            break;
        default:
            return e; // End of the closed expression.
        }
}

// Parse a concatenation.
static Tree* parseConc(const char* pat, int* i, Tree** pos) {
    Tree *e, *e1;
    e = parseOneClosed(pat, i, pos);
    if (e == NULL)
        return NULL;
    switch (pat[*i]) {
    case Or:
    case ClosePar:
    case 0: // Alternation or the end of the pattern.
        break;
    default: // This must be a concatenation.
        e1 = (Tree*)malloc(sizeof(Tree));
        e1->type = CONC;
        e1->e1 = e;
        e = e1;
        e->e2 = parseConc(pat, i, pos);
        if (e->e2 == NULL) {
            freeTree(e);
            return NULL;
        }
        e->eps = e->e1->eps && e->e2->eps;
        e->maskPos = e->firstPos = e->lastPos = NULL;
        break;
    }
    return e;
}

// Parse a disjunction.
static Tree* parseOr(const char* pat, int* i, Tree** pos) {
    Tree *e, *e1;
    e = parseConc(pat, i, pos);
    if (e == NULL)
        return NULL;
    switch (pat[*i]) {
    case ClosePar:
    case 0: // End of the pattern.
        break;
    default: // This must be an alternation.
        e1 = (Tree*)malloc(sizeof(Tree));
        e1->type = OOR;
        e1->e1 = e;
        e = e1;
        (*i)++; // Skip `|`.
        e->e2 = parseOr(pat, i, pos);
        if (e->e2 == NULL) {
            freeTree(e);
            return NULL;
        }
        e->eps = e->e1->eps || e->e2->eps;
        e->maskPos = e->firstPos = e->lastPos = NULL;
        break;
    }
    return e;
}

static void simpFree(Tree* e, Tree** pos, int m) {
    int i;
    if (e == NULL)
        return;
    simpFree(e->e1, pos, m);
    simpFree(e->e2, pos, m);
    for (i = 0; i < m; i++)
        if (pos[i] == e)
            pos[i] = NULL;
}

static Tree* simplify(Tree* e, Tree** pos, int m) {
    int i;
    Tree* aux = e;
    switch (e->type) {
    case STR: // Nothing to do.
        break;
    case OOR: // An alternation of two classes is a class; C|eps becomes C?.
        e->e1 = simplify(e->e1, pos, m);
        e->e2 = simplify(e->e2, pos, m);
        if ((e->e1->type == STR) && (e->e2->type == STR) && (e->e1->eps == e->e2->eps)) {
            for (i = 0; i < m; i++)
                if ((pos[i] == e->e1) || (pos[i] == e->e2))
                    pos[i] = e;
            e->type = STR;
            e->eps = e->e1->eps;
            free(e->e1);
            e->e1 = NULL;
            free(e->e2);
            e->e2 = NULL;
        } else if ((e->e1->type == STR) && e->e1->eps && (e->e2->type == STR) && !e->e2->eps) {
            e->e1->type = QUESTION;
            e->e1->e1 = e->e2;
            e = e->e1;
            free(aux);
        } else if ((e->e2->type == STR) && e->e2->eps && (e->e1->type == STR) && !e->e1->eps) {
            e->e2->type = QUESTION;
            e->e2->e1 = e->e1;
            e = e->e2;
            free(aux);
        } else if ((e->e2->type == STR) && e->e2->eps && (e->e1->type == STR) && e->e1->eps) {
            freeTree(e->e1);
            e = e->e2;
            free(aux);
        }
        break;
    case CONC: // Concatenation with epsilon can be removed.
        e->e1 = simplify(e->e1, pos, m);
        e->e2 = simplify(e->e2, pos, m);
        if ((e->e1->type == STR) && e->e1->eps) {
            freeTree(e->e1);
            e = e->e2;
            free(aux);
        } else if ((e->e2->type == STR) && e->e2->eps) {
            freeTree(e->e2);
            e = e->e1;
            free(aux);
        }
        break;
    case STAR: // ** = *, ?* = *, +* = *, eps* = eps.
        e->e1 = simplify(e->e1, pos, m);
        if ((e->e1->type == PLUS) || (e->e1->type == QUESTION) || (e->e1->type == STAR)) {
            e = e->e1;
            e->type = STAR;
            e->eps = true;
            free(aux);
        } else if ((e->e1->type == STR) && e->e1->eps) {
            e = e->e1;
            free(aux);
        }
        break;
    case QUESTION: // *? = *, ?? = ?, +? = *, eps? = eps.
        e->e1 = simplify(e->e1, pos, m);
        if ((e->e1->type == STAR) || (e->e1->type == PLUS)) {
            e = e->e1;
            e->type = STAR;
            e->eps = true;
            free(aux);
        } else if (e->e1->type == QUESTION) {
            e = e->e1;
            free(aux);
        } else if ((e->e1->type == STR) && e->e1->eps) {
            e = e->e1;
            free(aux);
        }
        break;
    case PLUS:
        // Remove `+` at the beginning and end: *+ = *, ?+ = *, ++ = +,
        // eps+ = eps.
        e->e1 = simplify(e->e1, pos, m);
        if ((e->e1->type == STAR) || (e->e1->type == QUESTION)) {
            e = e->e1;
            e->type = STAR;
            e->eps = true;
            free(aux);
        } else if (e->e1->type == PLUS) {
            e = e->e1;
            free(aux);
        } else if ((e->e1->type == STR) && e->e1->eps) {
            e = e->e1;
            free(aux);
        }
        break;
    }
    return e;
}

// Compute `maskPos`, the positions covered by the subexpression.
void setMaskPos(Tree* e, int L) {
    switch (e->type) {
    case STR:
        e->maskPos = ZERO(createMask(L), L);
        if (!e->eps)
            SET(e->maskPos, e->pos);
        break;
    case STAR:
    case PLUS:
    case QUESTION:
        setMaskPos(e->e1, L);
        e->maskPos = COPY(createMask(L), e->e1->maskPos, L);
        break;
    case OOR:
    case CONC:
        setMaskPos(e->e1, L);
        setMaskPos(e->e2, L);
        e->maskPos = OR(COPY(createMask(L), e->e1->maskPos, L), e->e2->maskPos, L);
        break;
    }
}

// Parse the regular expression and map each character to its destination node.
//
// If `simple` is true, the parser also performs the internal simplification
// pass. Returns `NULL` on syntax errors.
Tree* parse(const char* pat, int m, Tree** pos, bool simple) {
    Tree* e;
    int i;

    if (m == 0)
        return NULL; // Empty pattern.
    for (i = 0; i < m; i++)
        pos[i] = NULL;
    i = 0;
    // Parse the expression.
    e = parseOr(pat, &i, pos);
    if (e == NULL)
        return NULL;
    // Simplify the expression.
    if (simple)
        e = simplify(e, pos, m);
    return e;
}

} // namespace nrgrep
} // namespace detail
} // namespace rpq
