#ifndef CGD_CLTJ_DETAIL_INDEX_BUILDER_HPP
#define CGD_CLTJ_DETAIL_INDEX_BUILDER_HPP

#include <cstdint>
#include <vector>
#include <cgd/cltj/config.hpp>

namespace cgd::cltj {

namespace helper {

static bool equal(const cgd::rdf::triple& a, const cgd::rdf::triple& b, const spo_order_type& order, const uint64_t l) {
    for (uint64_t i = 0; i <= l; ++i) {
        if (a[order[i]] != b[order[i]])
            return false;
    }
    return true;
}

static bool same_parent(const cgd::rdf::triple& a, const cgd::rdf::triple& b, const spo_order_type& order,
                        const uint64_t l) {
    for (uint64_t i = 0; i < l; ++i) {
        if (a[order[i]] != b[order[i]])
            return false;
    }
    return true;
}

static void sym_root(const std::vector<cgd::rdf::triple>& D, const spo_order_type& order, std::vector<uint32_t>& syms) {
    if (D.empty())
        return;

    cgd::rdf::triple prev;
    cgd::rdf::triple curr = D.front();
    for (uint64_t i = 1; i < D.size(); ++i) {
        prev = D[i - 1];
        curr = D[i];
        if (!helper::equal(prev, curr, order, 0)) {
            syms.emplace_back(prev[order[0]]);
        }
    }

    syms.emplace_back(curr[order[0]]);
}

static void sym_level(const std::vector<cgd::rdf::triple>& D, const spo_order_type& order, uint64_t beg_level,
                      uint64_t end_level, std::vector<uint32_t>& syms, std::vector<uint64_t>& lengths) {
    if (D.empty())
        return;

    cgd::rdf::triple prev;
    cgd::rdf::triple curr = D.front();
    uint64_t children;
    for (uint32_t l = beg_level; l < end_level; ++l) {
        children = 1;
        for (uint64_t i = 1; i < D.size(); ++i) {
            prev = D[i - 1];
            curr = D[i];
            if (!helper::equal(prev, curr, order, l)) {
                syms.emplace_back(prev[order[l]]);
                if (!same_parent(prev, curr, order, l)) { // false when parent is the root
                    lengths.emplace_back(children);
                    children = 1;
                } else {
                    ++children;
                }
            }
        }
        syms.emplace_back(curr[order[l]]);
        lengths.emplace_back(children);
    }
}

static void sym_level(std::vector<cgd::rdf::triple>::iterator beg, std::vector<cgd::rdf::triple>::iterator end,
                      const spo_order_type& order, uint64_t level, uint64_t end_level, std::vector<uint32_t>& syms,
                      std::vector<uint64_t>& lengths) {
    std::vector<cgd::rdf::triple>::iterator prev, curr;
    uint64_t children;

    for (uint32_t l = level; l < end_level; ++l) {
        children = 1;
        prev = beg;
        curr = beg + 1;
        while (curr != end) {
            if (!helper::equal(*prev, *curr, order, l)) {
                syms.emplace_back(prev->at(order[l]));
                if (!same_parent(*prev, *curr, order, l)) { // false when parent is the root
                    lengths.emplace_back(children);
                    children = 1;
                } else {
                    ++children;
                }
            }
            ++curr;
            ++prev;
        }
        syms.emplace_back(prev->at(order[l]));
        lengths.emplace_back(children);
    }
}

} // namespace helper
} // namespace cltj

#endif // CGD_CLTJ_DETAIL_INDEX_BUILDER_HPP
