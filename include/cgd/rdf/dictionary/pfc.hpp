/*
 * pfc.hpp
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

#ifndef CGD_RDF_DICTIONARY_PFC_HPP
#define CGD_RDF_DICTIONARY_PFC_HPP

#include <vector>
#include <cstdint>
#include <string>
#include <iostream>
#include <tuple>

namespace cgd::rdf::dictionary {
class PFC;

// Pointer to a PFC bucket or next free ID in the free list.
struct EmptyOrPFC {
    union {
        PFC* pfc;
        uint64_t next_empty;
    } info;
    uint64_t ptr_str = 0; // 0 => no cached string
};

// Plain Front Coding (PFC) bucket.
class PFC {
  public:
    PFC() : current_size(0), text_string("") {}

    PFC(std::string& initial_string, uint64_t initial_size) : current_size(initial_size), text_string(initial_string) {}

    explicit PFC(PFC* o) {
        text_string = o->text_string;
        current_size = o->current_size;
    }

    uint64_t serialize(std::ostream& out) {
        uint64_t w_bytes = 0;
        out.write((char*)&current_size, sizeof(current_size));
        w_bytes += sizeof(current_size);
        size_t string_size = text_string.size();
        out.write((char*)&string_size, sizeof(string_size));
        w_bytes += sizeof(string_size);
        out.write((char*)&(text_string[0]), string_size);
        w_bytes += string_size;
        return w_bytes;
    }

    void load(std::istream& in) {
        size_t string_size;
        in.read((char*)&current_size, sizeof(current_size));
        in.read((char*)&string_size, sizeof(string_size));
        text_string.resize(string_size);
        in.read((char*)&(text_string[0]), string_size);
    }

    void load(std::istream& in, std::vector<EmptyOrPFC>& id_map) {
        size_t string_size;
        in.read((char*)&current_size, sizeof(current_size));
        in.read((char*)&string_size, sizeof(string_size));
        text_string.resize(string_size);
        in.read((char*)&(text_string[0]), string_size);

        uint64_t curr_id = 0;
        uint64_t index = 0;

        // Get first word
        curr_id = decode_number(index);
        index = text_string.find_first_of('\0', index) + 1;
        id_map[curr_id - 1].info.pfc = this;

        // Populate ID map
        while (index < text_string.size()) {
            curr_id = decode_number(index);
            decode_number(index);
            index = text_string.find_first_of('\0', index) + 1;
            id_map[curr_id - 1].info.pfc = this;
        }
    }

    void insert(const std::string& s, uint64_t id) {
        uint64_t index = 0, curr_index = 0;
        std::string prev = "\0", curr = "\0";
        uint64_t curr_id = 0;

        if (text_string.size() == 0) {
            text_string += encode_number(id) + s + '\0';
            current_size++;
            return;
        }

        curr_id = decode_number(index);
        curr = read_string(index);

        while (index < text_string.size() && s.compare(curr) > 0) {
            prev = curr;
            curr_index = index;
            curr_id = decode_number(index);
            uint64_t lcp = decode_number(index);
            read_string(index, curr, prev, lcp);
        }

        int comp = s.compare(curr);

        if (prev == "\0" && comp < 0) {
            // Insert at the front
            std::string r = encode_number(id);
            r += s + '\0';
            uint64_t lcp = longest_common_prefix(s, curr, std::min(s.size(), curr.size()));
            text_string.erase(0, index);
            std::string p = encode_number(curr_id) + encode_number(lcp) + curr.substr(lcp) + '\0';
            text_string.insert(0, r + p);
        } else if (index >= text_string.size() && comp > 0) {
            // Insert at the end
            uint64_t lcp = longest_common_prefix(s, curr, std::min(s.size(), curr.size()));
            text_string += encode_number(id) + encode_number(lcp) + s.substr(lcp) + '\0';
        } else {
            // Insert in the middle and update next entry
            uint64_t lcp_prev = longest_common_prefix(prev, s, std::min(s.size(), prev.size()));
            uint64_t lcp_after = longest_common_prefix(s, curr, std::min(s.size(), curr.size()));
            text_string.erase(curr_index, index - curr_index);
            std::string r = encode_number(id) + encode_number(lcp_prev) + s.substr(lcp_prev) + '\0';
            std::string p = encode_number(curr_id) + encode_number(lcp_after) + curr.substr(lcp_after) + '\0';
            text_string.insert(curr_index, r + p);
        }

        current_size++;
    }

    void append(const std::string& s, uint64_t id, std::string& prev) {
        if (text_string.empty()) {
            text_string += encode_number(id) + s + '\0';
            current_size++;
            return;
        }

        uint64_t lcp = longest_common_prefix(s, prev, std::min(s.size(), prev.size()));
        text_string += encode_number(id) + encode_number(lcp) + s.substr(lcp) + '\0';
        current_size++;
    }

    uint64_t get_or_insert(const std::string& s, uint64_t id) {
        uint64_t index = 0, curr_index = 0;
        std::string prev = "\0", curr = "\0";
        uint64_t curr_id = 0;

        if (text_string.size() == 0) {
            text_string += encode_number(id) + s + '\0';
            current_size++;
            return id;
        }

        curr_id = decode_number(index);
        read_string(index, curr);

        while (index < text_string.size() && s.compare(curr) > 0) {
            prev = curr;
            curr_index = index;
            curr_id = decode_number(index);
            uint64_t lcp = decode_number(index);
            read_string(index, curr, prev, lcp);
        }

        int comp = s.compare(curr);

        if (comp == 0) {
            return curr_id;
        }

        if (prev == "\0" && comp < 0) {
            // Insert at the front
            std::string r = encode_number(id);
            r += s + '\0';
            uint64_t lcp = longest_common_prefix(s, curr, std::min(s.size(), curr.size()));
            text_string.erase(0, index);
            std::string p = encode_number(curr_id) + encode_number(lcp) + curr.substr(lcp) + '\0';
            text_string.insert(0, r + p);
        } else if (index >= text_string.size() && comp > 0) {
            // Insert at the end
            uint64_t lcp = longest_common_prefix(s, curr, std::min(s.size(), curr.size()));
            text_string += encode_number(id) + encode_number(lcp) + s.substr(lcp) + '\0';
        } else {
            // Insert in the middle and update next entry
            uint64_t lcp_prev = longest_common_prefix(prev, s, std::min(s.size(), prev.size()));
            uint64_t lcp_after = longest_common_prefix(s, curr, std::min(s.size(), curr.size()));
            text_string.erase(curr_index, index - curr_index);
            std::string r = encode_number(id) + encode_number(lcp_prev) + s.substr(lcp_prev) + '\0';
            std::string p = encode_number(curr_id) + encode_number(lcp_after) + curr.substr(lcp_after) + '\0';
            text_string.insert(curr_index, r + p);
        }

        current_size++;
        return id;
    }

    uint64_t locate(const std::string& s) {
        uint64_t index = 0;
        std::string prev, curr;
        uint64_t curr_id;

        curr_id = decode_number(index);
        read_string(index, curr);
        prev = curr;
        while (index < text_string.size()) {
            if (curr == s) {
                return curr_id;
            }
            curr_id = decode_number(index);
            uint64_t lcp = decode_number(index);
            read_string(index, curr, prev, lcp);
            prev = curr;
        }

        if (curr == s) {
            return curr_id;
        }

        return 0;
    }

    std::string extract(uint64_t i) {
        uint64_t index = 0;
        std::string prev, curr;
        uint64_t curr_id;

        curr_id = decode_number(index);
        read_string(index, curr);
        prev = curr;
        while (index < text_string.size()) {
            if (curr_id == i) {
                return curr;
            }
            curr_id = decode_number(index);
            uint64_t lcp = decode_number(index);
            read_string(index, curr, prev, lcp);
            prev = curr;
        }

        if (curr_id == i) {
            return curr;
        }

        throw std::invalid_argument("ID is not asociated to any string in Plain Front Coding");
    }

    uint64_t elim(const std::string& s) {
        uint64_t index = 0, curr_index = 0;
        std::string prev = "\0", curr = "\0";
        uint64_t curr_id = 0, curr_lcp = 0;

        curr_id = decode_number(index);
        curr = read_string(index);

        while (index < text_string.size() && s.compare(curr) != 0) {
            prev = curr;
            curr_index = index;
            curr_id = decode_number(index);
            curr_lcp = decode_number(index);
            read_string(index, curr, prev, curr_lcp);
        }

        if (index >= text_string.size() && s.compare(curr) != 0) {
            throw std::invalid_argument(s + " not in PFC");
        }

        if (index >= text_string.size()) {
            // Delete at the end
            text_string.erase(curr_index, text_string.size());
        } else if (prev == "\0") {
            // Delete at the front
            uint64_t next_id = decode_number(index);
            uint64_t lcp = decode_number(index);
            std::string next = encode_number(next_id) + curr.substr(0, lcp) + read_string(index) + '\0';
            text_string.erase(0, index);
            text_string.insert(0, next);
        } else {
            // Delete and update next entry
            uint64_t next_id = decode_number(index);
            uint64_t lcp_next = decode_number(index);
            std::string next;
            read_string(index, next, curr, lcp_next);
            uint64_t lcp_with_prev = std::min(curr_lcp, lcp_next);
            std::string p = encode_number(next_id) + encode_number(lcp_with_prev) + next.substr(lcp_with_prev) + '\0';
            text_string.erase(curr_index, index - curr_index);
            text_string.insert(curr_index, p);
        }

        current_size--;
        return curr_id;
    }

    void elim(const uint64_t& id) {
        uint64_t index = 0, curr_index = 0;
        std::string prev = "\0", curr = "\0";
        uint64_t curr_id = 0;

        curr_id = decode_number(index);
        read_string(index, curr);

        while (index < text_string.size() && curr_id != id) {
            prev = curr;
            curr_index = index;
            curr_id = decode_number(index);
            uint64_t lcp = decode_number(index);
            read_string(index, curr, prev, lcp);
        }

        if (index >= text_string.size() && curr_id != id) {
            throw std::invalid_argument(std::to_string(id) + " not in PFC");
        }

        if (index >= text_string.size()) {
            // Delete at the end
            text_string.erase(curr_index, text_string.size());
        } else if (prev == "\0") {
            // Delete at the front
            uint64_t next_id = decode_number(index);
            uint64_t lcp = decode_number(index);
            std::string next = encode_number(next_id) + curr.substr(0, lcp) + read_string(index) + '\0';
            text_string.erase(0, index);
            text_string.insert(0, next);
        } else {
            // Delete and update next entry
            uint64_t next_id = decode_number(index);
            uint64_t lcp = decode_number(index);
            std::string next;
            read_string(index, next, curr, lcp);
            uint64_t lcp_with_prev = longest_common_prefix(prev, next, std::min(prev.size(), next.size()));
            std::string p = encode_number(next_id) + encode_number(lcp_with_prev) + next.substr(lcp_with_prev) + '\0';
            text_string.erase(curr_index, index - curr_index);
            text_string.insert(curr_index, p);
        }

        current_size--;
    }

    // Splits PFC into two halves, returning second half string and size
    std::tuple<std::string, uint64_t> split() {
        uint64_t index = 0, counter = 1;
        uint64_t middle = current_size / 2;
        std::string prev = "\0", curr = "\0";

        decode_number(index);
        read_string(index, curr);

        while (counter < middle) {
            prev = curr;
            decode_number(index);
            uint64_t lcp = decode_number(index);
            read_string(index, curr, prev, lcp);
            counter++;
        }

        std::string second_half = text_string.substr(index);
        text_string.erase(index, text_string.size());
        index = 0;
        uint64_t first_id = decode_number(second_half, index);
        uint64_t decode_id = decode_number(second_half, index);
        std::string first_word;
        read_string(second_half, index, first_word, curr, decode_id);
        second_half.erase(0, index);
        second_half.insert(0, encode_number(first_id) + first_word + '\0');
        std::tuple<std::string, uint64_t> response = std::make_tuple(second_half, current_size - middle);

        current_size = middle;
        text_string.shrink_to_fit();

        return response;
    }

    void fuse(std::string& new_half, uint64_t new_words_counter) {
        uint64_t index = 0;
        std::string prev = "\0", curr = "\0";

        decode_number(index);
        read_string(index, curr);

        while (index < text_string.size()) {
            prev = curr;
            decode_number(index);
            uint64_t lcp = decode_number(index);
            read_string(index, curr, prev, lcp);
        }

        index = 0;
        uint64_t new_id = decode_number(new_half, index);
        std::string first_word = read_string(new_half, index);
        uint64_t lcp = longest_common_prefix(curr, first_word, std::min(curr.size(), first_word.size()));
        new_half.erase(0, index);
        new_half.insert(0, encode_number(new_id) + encode_number(lcp) + first_word.substr(lcp) + '\0');
        text_string += new_half;
        current_size += new_words_counter;
    }

    std::vector<uint64_t> all_ids() {
        uint64_t index = 0;
        std::vector<uint64_t> ids;

        ids.push_back(decode_number(index));
        index = text_string.find_first_of('\0', index) + 1;

        while (index < text_string.size()) {
            ids.push_back(decode_number(index));
            decode_number(index);
            index = text_string.find_first_of('\0', index) + 1;
        }

        return ids;
    }

    std::string first_word() {
        uint64_t index = 0;
        decode_number(index);
        return read_string(index);
    }

    uint64_t size() {
        return current_size;
    }

    size_t bit_size() {
        return text_string.capacity() * 8 + sizeof(current_size) * 8;
    }

    std::string pfc_string() {
        return text_string;
    }

  private:
    uint64_t current_size;   // Amount of words stored in the PFC
    std::string text_string; // The actual bytes of the PFC

    std::string read_string(uint64_t& index) {
        uint64_t new_index = text_string.find_first_of('\0', index);
        std::string current = text_string.substr(index, new_index - index);
        index = new_index + 1;
        return current;
    }

    void read_string(uint64_t& index, std::string& container) {
        uint64_t new_index = text_string.find_first_of('\0', index);
        container = text_string.substr(index, new_index - index);
        index = new_index + 1;
    }

    void read_string(uint64_t& index, std::string& container, const std::string& prev, const uint64_t& lcp) {
        uint64_t new_index = text_string.find_first_of('\0', index);
        container = prev.substr(0, lcp) + text_string.substr(index, new_index - index);
        index = new_index + 1;
    }

    std::string read_string(const std::string& target, uint64_t& index) {
        uint64_t new_index = target.find_first_of('\0', index);
        std::string current = target.substr(index, new_index - index);
        index = new_index + 1;
        return current;
    }

    void read_string(const std::string& target, uint64_t& index, std::string& container, const std::string& prev,
                     const uint64_t& lcp) {
        uint64_t new_index = target.find_first_of('\0', index);
        container = prev.substr(0, lcp) + target.substr(index, new_index - index);
        index = new_index + 1;
    }

    std::string encode_number(uint64_t n) {
        std::string s = "";

        while (n > 127) {
            s += (u_char)(n & 127);
            n >>= 7;
        }

        s += (u_char)(n | 0x80);

        return s;
    }

    uint64_t decode_number(uint64_t& index) {
        uint64_t n = 0;
        uint64_t shift = 0;

        while (!(text_string[index] & 0x80)) {
            n |= (text_string[index] & 127) << shift;
            index++;
            shift += 7;
        }

        n |= (text_string[index] & 127) << shift;
        index++;

        return n;
    }

    uint64_t decode_number(const std::string& s, uint64_t& index) {
        uint64_t n = 0;
        uint64_t shift = 0;

        while (!(s[index] & 0x80)) {
            n |= (s[index] & 127) << shift;
            index++;
            shift += 7;
        }

        n |= (s[index] & 127) << shift;
        index++;

        return n;
    }

    uint64_t longest_common_prefix(const std::string& s1, const std::string& s2, size_t max_length) {
        uint64_t index = 0;
        while (index < max_length && (s1[index] == s2[index]))
            index++;
        return index;
    }
};

} // namespace dict

#endif // CGD_RDF_DICTIONARY_PFC_HPP
