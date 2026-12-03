/*
 * cltj_utils.hpp
 * Copyright (C) 2020 Adrián Gómez Brandón
 *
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

#ifndef CGD_LTJ_TRAITS_HPP
#define CGD_LTJ_TRAITS_HPP

#include <cstdint>
#include <cgd/cltj/config.hpp>

namespace cgd::ltj {

namespace util {

struct trait_size {
    template <class Iterator> static uint64_t subject(Iterator& iter) {
        if (iter.nfixed == 0)
            return -1ULL - 1;
        if (iter.nfixed == 1) {
            return iter.subtree_size_fixed1(cgd::rdf::s);
        } else {
            return iter.subtree_size_fixed2();
        }
    }

    template <class Iterator> static uint64_t predicate(Iterator& iter) {
        if (iter.nfixed == 0)
            return -1ULL - 1;
        if (iter.nfixed == 1) {
            return iter.subtree_size_fixed1(cgd::rdf::p);
        } else {
            return iter.subtree_size_fixed2();
        }
    }

    template <class Iterator> static uint64_t object(Iterator& iter) {
        if (iter.nfixed == 0)
            return -1ULL - 1;
        if (iter.nfixed == 1) {
            return iter.subtree_size_fixed1(cgd::rdf::o);
        } else {
            return iter.subtree_size_fixed2();
        }
    }
};

struct trait_distinct {
    template <class Iterator> static uint64_t subject(Iterator& iter) {
        return iter.children(cgd::rdf::s);
    }

    template <class Iterator> static uint64_t predicate(Iterator& iter) {
        return iter.children(cgd::rdf::p);
    }

    template <class Iterator> static uint64_t object(Iterator& iter) {
        return iter.children(cgd::rdf::o);
    }
};

} // namespace util
} // namespace ltj

#endif // CGD_LTJ_TRAITS_HPP
