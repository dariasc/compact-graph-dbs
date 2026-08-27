/*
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

#ifndef CGD_RDF_DICTIONARY_MAP_HPP
#define CGD_RDF_DICTIONARY_MAP_HPP

#include <map>
#include <sdsl/int_vector.hpp>
#include <string>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <vector>

#include <cgd/rdf/dictionary/pfc.hpp>
#include <cgd/rdf/types.hpp>

namespace cgd::rdf::dictionary {

// Dictionary mapping strings to integer IDs using a binary tree of Plain Front Coding (PFC) blocks.
template <uint64_t MINSIZE, uint64_t MAXSIZE> class dict_map {
  public:
    typedef uint64_t size_type;
    typedef uint64_t value_type;

  private:
    class node;
    node* root = NULL;
    std::vector<EmptyOrPFC> id_map;
    // Cached strings
    std::vector<std::string> cache;
    // Queue of free IDs
    uint64_t first_empty = 0, last_empty = 0, free_ids_size = 0;

    void copy(const dict_map& o) {
        std::unordered_map<PFC*, PFC*> ht; // mapping between PFCs
        root = (o.root)->clone(ht);
        cache = o.cache;
        first_empty = o.first_empty;
        last_empty = o.last_empty;
        free_ids_size = o.free_ids_size;
        id_map = o.id_map;
        for (uint64_t i = 0; i < id_map.size(); ++i) {
            auto it = ht.find(id_map[i].info.pfc);
            if (it != ht.end()) {
                id_map[i].info.pfc = it->second;
            }
        }
    }

  public:
    dict_map() {
        root = new node();
    }

    explicit dict_map(std::string& val) {
        root = new node(val, 1);
        id_map.push_back({.pfc = root->get_pfc()});
    }

    // Bulk load from a map
    explicit dict_map(std::map<std::string, uint64_t>& dict) {
        auto pfc_size = (MAXSIZE + MINSIZE) / 2;
        auto size = (dict.size() + pfc_size - 1) / pfc_size;

        // 1. Build leaves
        std::vector<node*> nodes(size);
        size_type pfc_i;
        for (pfc_i = 0; pfc_i < size; ++pfc_i) {
            nodes[pfc_i] = new node();
        }

        // 2. Append strings in leaves
        pfc_i = 0;
        size_type k = 0;
        std::string prev = "\0";
        id_map.resize(dict.size());
        for (auto& p : dict) {
            id_map[p.second - 1].info.pfc = nodes[pfc_i]->get_pfc();
            nodes[pfc_i]->get_pfc()->append(p.first, p.second, prev);
            prev = p.first;
            ++k;
            if (k % pfc_size == 0) {
                ++pfc_i;
                prev = "\0";
            }
        }
        dict.clear();

        // 3. Build tree
        while (size > 1) {
            for (pfc_i = 0; pfc_i < size - (size % 2); pfc_i += 2) {
                node* n = new node(nodes[pfc_i], nodes[pfc_i + 1]);
                nodes[pfc_i / 2] = n;
            }
            if (size % 2 == 1) {
                nodes[(size - 1) / 2] = nodes[size - 1];
            }
            size = (size + 1) / 2;
        }
        root = nodes[0];
    }

    dict_map(const dict_map& o) {
        copy(o);
    }

    dict_map(dict_map&& o) {
        *this = std::move(o);
        o.root = NULL;
    }

    dict_map& operator=(const dict_map& o) {
        if (this != &o) {
            copy(o);
        }
        return *this;
    }

    dict_map& operator=(dict_map&& o) {
        if (this != &o) {
            root = o.root;
            o.root = NULL;
            cache = std::move(o.cache);
            id_map = std::move(o.id_map);
            first_empty = o.first_empty;
            last_empty = o.last_empty;
            free_ids_size = o.free_ids_size;
        }
        return *this;
    }

    void swap(dict_map& o) {
        std::swap(root, o.root);
        std::swap(cache, o.cache);
        std::swap(id_map, o.id_map);
        std::swap(first_empty, o.first_empty);
        std::swap(last_empty, o.last_empty);
        std::swap(free_ids_size, o.free_ids_size);
    }

    ~dict_map() {
        if (root != NULL) {
            root->free_mem();
            delete root;
        }
    }

    void reset_cache() {
        cache.clear();
        for (uint64_t i = 0; i < id_map.size(); ++i) {
            id_map[i].ptr_str = 0;
        }
    }

    uint64_t serialize(std::ostream& out) {
        uint64_t w_bytes = 0;
        size_t map_size = id_map.size();

        out.write((char*)&map_size, sizeof(map_size));
        w_bytes += sizeof(map_size);
        w_bytes += root->serialize(out);
        out.write((char*)&free_ids_size, sizeof(uint64_t));
        w_bytes += sizeof(uint64_t);
        out.write((char*)&first_empty, sizeof(uint64_t));
        w_bytes += sizeof(uint64_t);

        if (free_ids_size > 0) {
            for (uint64_t i = 0; i < free_ids_size - 1; i++) {
                out.write((char*)&id_map[first_empty - 1].info.next_empty, sizeof(uint64_t));
                first_empty = id_map[first_empty - 1].info.next_empty;
                w_bytes += sizeof(uint64_t);
            }
        }

        return w_bytes;
    }

    uint64_t serialize(std::ostream& out, sdsl::structure_tree_node* v = nullptr, std::string name = "") const {
        sdsl::structure_tree_node* child = sdsl::structure_tree::add_child(v, name, "dict_map");
        uint64_t written_bytes = 0;
        size_t map_size = id_map.size();

        written_bytes += sdsl::write_member(map_size, out, child, "map_size");
        written_bytes += root->serialize(out);
        written_bytes += sdsl::write_member(free_ids_size, out, child, "free_ids_size");
        written_bytes += sdsl::write_member(first_empty, out, child, "first_empty");
        if (free_ids_size > 0) {
            auto empty_ptr = first_empty;
            for (uint64_t i = 0; i < free_ids_size - 1; i++) {
                out.write((char*)&id_map[empty_ptr - 1].info.next_empty, sizeof(uint64_t));
                empty_ptr = id_map[empty_ptr - 1].info.next_empty;
                written_bytes += sizeof(uint64_t);
            }
        }
        sdsl::structure_tree::add_size(child, written_bytes);

        return written_bytes;
    }

    void load(std::istream& in) {
        size_t map_size;

        sdsl::read_member(map_size, in);
        id_map = std::vector<EmptyOrPFC>(map_size);
        root = new node();
        root->load(in, id_map);
        sdsl::read_member(free_ids_size, in);
        sdsl::read_member(first_empty, in);
        uint64_t tmp = 0;
        last_empty = first_empty;
        if (free_ids_size > 0) {
            for (uint64_t i = 0; i < free_ids_size - 1; i++) {
                in.read((char*)&tmp, sizeof(uint64_t));
                id_map[last_empty - 1].info.next_empty = tmp;
                last_empty = tmp;
            }
        }
    }

    uint64_t insert(const std::string& val) {
        uint64_t id;
        if (free_ids_size == 0) {
            id = id_map.size() + 1;
            EmptyOrPFC data;
            data.info.pfc = root->insert(val, id, id_map);
            id_map.push_back(data);
        } else {
            id = first_empty;
            if (free_ids_size == 1) {
                last_empty = 0;
                first_empty = 0;
            } else {
                first_empty = id_map[id - 1].info.next_empty;
            }
            id_map[id - 1].info.pfc = root->insert(val, id, id_map);
            free_ids_size--;
        }

        return id;
    }

    uint64_t get_or_insert(const std::string& val) {
        uint64_t id, found_id;
        std::tuple<uint64_t, PFC*> res;
        if (free_ids_size == 0) {
            id = id_map.size() + 1;
            res = root->get_or_insert(val, id, id_map);
            found_id = std::get<0>(res);
            if (found_id == id) {
                EmptyOrPFC data;
                data.info.pfc = std::get<1>(res);
                id_map.push_back(data);
            }
        } else {
            id = first_empty;
            res = root->get_or_insert(val, id, id_map);
            found_id = std::get<0>(res);
            if (found_id == id) {
                if (free_ids_size == 1) {
                    last_empty = 0;
                    first_empty = 0;
                } else {
                    first_empty = id_map[id - 1].info.next_empty;
                }
                id_map[id - 1].info.pfc = std::get<1>(res);
                free_ids_size--;
            }
        }

        return found_id;
    }

    cgd::rdf::triple get_or_insert_triple(const std::string& s, const std::string& p, const std::string& o) {
        return {this->get_or_insert(s), this->get_or_insert(p), this->get_or_insert(o)};
    }

    uint64_t eliminate(const std::string& val) {
        uint64_t elim_id = std::get<0>(root->eliminate(val, id_map));
        if (free_ids_size == 0) {
            first_empty = elim_id;
            id_map[elim_id - 1].info.pfc = nullptr;
        } else {
            id_map[last_empty - 1].info.next_empty = elim_id;
        }
        last_empty = elim_id;
        free_ids_size++;
        return elim_id;
    }

    void eliminate(const uint64_t id) {
        id_map[id - 1].info.pfc->elim(id);
        id_map[id - 1].info.pfc = nullptr;
        if (free_ids_size == 0) {
            first_empty = id;
        } else {
            id_map[last_empty - 1].info.next_empty = id;
        }
        last_empty = id;
        free_ids_size++;
    }

    uint64_t locate(const std::string& val) {
        return root->search(val);
    }

    std::string extract(uint64_t id) {
        assert(id > 0 && id - 1 < id_map.size());
        if (id_map[id - 1].ptr_str != 0) {
            return cache[id_map[id - 1].ptr_str - 1];
        }
        std::string res = id_map[id - 1].info.pfc->extract(id);
        cache.push_back(res);
        id_map[id - 1].ptr_str = cache.size();
        return res;
    }

    size_t size() {
        return id_map.size();
    }

    size_t bit_size() const {
        size_t id_size = 8 * sizeof(id_map) + 8 * id_map.size() * sizeof(EmptyOrPFC);
        return 8 * sizeof(root) + id_size + root->bit_size();
    }

    std::string root_value() {
        return root->get_value();
    }

    PFC* get_root_pfc() {
        return root->get_pfc();
    }
};

// Binary tree node for dictionary mapping
template <uint64_t MINSIZE, uint64_t MAXSIZE> class dict_map<MINSIZE, MAXSIZE>::node {
  public:
    node() {
        _is_leaf = true;
        pfc = new PFC();
    }

    node(std::string& val, uint64_t id) {
        _is_leaf = true;
        pfc = new PFC();
        pfc->insert(val, id);
    }

    node(PFC* p) {
        _is_leaf = true;
        pfc = p;
    }

    node(node* l, node* r) {
        _is_leaf = false;
        left = l;
        right = r;
    }

    void free_mem() {
        if (_is_leaf) {
            delete pfc;
        } else {
            if (left != NULL) {
                left->free_mem();
                delete left;
            }
            if (right != NULL) {
                right->free_mem();
                delete right;
            }
        }
    }

    node* clone(std::unordered_map<PFC*, PFC*>& ht) {
        node* n;
        if (_is_leaf) {
            n = new node();
            n->_is_leaf = _is_leaf;
            n->pfc = new PFC(pfc);
            ht.insert({pfc, n->pfc});
        } else {
            node* l = left->clone(ht);
            node* r = right->clone(ht);
            n = new node(l, r);
        }
        return n;
    }

    bool is_leaf() {
        return _is_leaf;
    }

    PFC* get_pfc() {
        return pfc;
    }

    size_t bit_size() const {
        size_t bs = 8 * sizeof(left) * 2;
        bs += 8 * sizeof(pfc);
        bs += 8 * sizeof(bool);
        if (_is_leaf) {
            return bs + pfc->bit_size();
        } else {
            return bs + left->bit_size() + right->bit_size();
        }
    }

    std::string get_value() {
        return pfc->first_word();
    }

    uint64_t serialize(std::ostream& out) {
        uint64_t w_bytes = 0;

        out.write((char*)&_is_leaf, sizeof(_is_leaf));
        w_bytes += sizeof(_is_leaf);

        if (_is_leaf) {
            w_bytes += pfc->serialize(out);
        } else {
            w_bytes += left->serialize(out);
            w_bytes += right->serialize(out);
        }

        return w_bytes;
    }

    PFC* load(std::istream& in, std::vector<EmptyOrPFC>& id_map) {
        size_t string_size;
        in.read((char*)&_is_leaf, sizeof(_is_leaf));

        if (_is_leaf) {
            pfc = new PFC();
            pfc->load(in, id_map);
            return pfc;
        } else {
            left = new node();
            PFC* left_pfc = left->load(in, id_map);
            right = new node();
            pfc = right->load(in, id_map);
            return left_pfc;
        }
    }

    PFC* insert(const std::string& val, const uint64_t& id, std::vector<EmptyOrPFC>& id_map) {
        if (is_leaf()) {
            pfc->insert(val, id);
            if (pfc->size() > MAXSIZE) {
                std::tuple<std::string, uint64_t> res = pfc->split();
                PFC* new_pfc = new PFC(std::get<0>(res), std::get<1>(res));
                _is_leaf = false;
                right = new node(new_pfc);
                left = new node(pfc);
                pfc = new_pfc;

                for (uint64_t id : pfc->all_ids()) {
                    id_map[id - 1].info.pfc = pfc;
                }

                if (val.compare(pfc->first_word()) >= 0)
                    return right->get_pfc();
                else
                    return left->get_pfc();
            }
            return pfc;
        } else {
            if (val.compare(pfc->first_word()) > 0) {
                return right->insert(val, id, id_map);
            } else {
                return left->insert(val, id, id_map);
            }
        }
    }

    std::tuple<uint64_t, PFC*> get_or_insert(const std::string& val, const uint64_t& id,
                                             std::vector<EmptyOrPFC>& id_map) {
        if (is_leaf()) {
            uint64_t new_id = pfc->get_or_insert(val, id);
            if (pfc->size() > MAXSIZE) {
                std::tuple<std::string, uint64_t> res = pfc->split();
                PFC* new_pfc = new PFC(std::get<0>(res), std::get<1>(res));
                _is_leaf = false;
                right = new node(new_pfc);
                left = new node(pfc);
                pfc = new_pfc;

                for (uint64_t id : pfc->all_ids()) {
                    id_map[id - 1].info.pfc = pfc;
                }

                if (val.compare(pfc->first_word()) >= 0)
                    return {new_id, right->get_pfc()};
                else
                    return {new_id, left->get_pfc()};
            }
            return {new_id, pfc};
        } else {
            int r = val.compare(pfc->first_word());
            if (r == 0) {
                uint64_t new_id = pfc->get_or_insert(val, id);
                return {new_id, pfc};
            } else if (r > 0) {
                return right->get_or_insert(val, id, id_map);
            } else {
                return left->get_or_insert(val, id, id_map);
            }
        }
    }

    std::tuple<uint64_t, uint64_t> eliminate(const std::string& val, std::vector<EmptyOrPFC>& id_map) {
        if (is_leaf()) {
            return {pfc->elim(val), pfc->size()};
        } else {
            int r = val.compare(pfc->first_word());
            std::tuple<uint64_t, uint64_t> res;
            uint64_t child_size = MAXSIZE;
            if (r == 0) {
                res = right->eliminate(val, id_map);
                child_size = std::get<1>(res);
            } else if (r < 0) {
                res = left->eliminate(val, id_map);
                child_size = std::get<1>(res);
            } else {
                res = right->eliminate(val, id_map);
                child_size = std::get<1>(res);
            }

            if (child_size < MINSIZE) {
                for (uint64_t id : right->pfc->all_ids()) {
                    id_map[id - 1].info.pfc = left->pfc;
                }

                std::string right_string = right->pfc->pfc_string();

                left->pfc->fuse(right_string, right->pfc->size());
                right->free_mem();
                delete right;
                _is_leaf = true;
                pfc = left->pfc;
                left->pfc = nullptr;
                delete left;

                if (pfc->size() > MAXSIZE) {
                    std::tuple<std::string, uint64_t> split_res = pfc->split();
                    PFC* new_pfc = new PFC(std::get<0>(split_res), std::get<1>(split_res));
                    _is_leaf = false;
                    right = new node(new_pfc);
                    left = new node(pfc);
                    pfc = new_pfc;

                    for (uint64_t id : pfc->all_ids()) {
                        id_map[id - 1].info.pfc = pfc;
                    }
                }
            }

            return {std::get<0>(res), MAXSIZE};
        }
    }

    uint64_t search(const std::string& val) {
        if (is_leaf()) {
            return pfc->locate(val);
        } else {
            int r = val.compare(pfc->first_word());
            if (r == 0) {
                return pfc->locate(val);
            } else if (r < 0) {
                return left->search(val);
            } else {
                return right->search(val);
            }
        }
    }

  private:
    bool _is_leaf = false;
    node* left = NULL;
    node* right = NULL;
    PFC* pfc = NULL;
};

typedef dict_map<32, 128> basic_map;

} // namespace dict

#endif // CGD_RDF_DICTIONARY_MAP_HPP
