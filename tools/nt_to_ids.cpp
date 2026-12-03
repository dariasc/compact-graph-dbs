#include <cstdint>
#include <fstream>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

#include <absl/container/flat_hash_map.h>

#include <cgd/rdf/ntriples.hpp>

namespace {

using id_type = uint32_t;
using id_map = absl::flat_hash_map<std::string, id_type>;

id_type get_id(const std::string& term, id_map& ids) {
    const auto found = ids.find(term);
    if (found != ids.end()) {
        return found->second;
    }
    if (ids.size() == std::numeric_limits<id_type>::max()) {
        throw std::runtime_error("dictionary exceeds the 32-bit ID range");
    }

    const auto id = static_cast<id_type>(ids.size() + 1);
    ids.emplace(term, id);
    return id;
}

void write_mapping(const std::string& path, const id_map& terms) {
    std::ofstream output(path);
    if (!output) {
        throw std::runtime_error("cannot open output file '" + path + "'");
    }

    std::vector<const std::string*> terms_by_id(terms.size());
    for (const auto& term : terms) {
        terms_by_id[term.second - 1] = &term.first;
    }
    for (std::size_t i = 0; i < terms_by_id.size(); ++i) {
        output << i + 1 << ' ' << *terms_by_id[i] << '\n';
    }
    output.close();
    if (!output) {
        throw std::runtime_error("failed while writing output file '" + path + "'");
    }
}

int convert(const std::string& input_path, const std::string& output_path) {
    if (input_path == output_path) {
        std::cerr << "Input and output paths must be different.\n";
        return 1;
    }
    std::ifstream input(input_path);
    if (!input) {
        std::cerr << "Cannot open input file '" << input_path << "'.\n";
        return 1;
    }
    std::ofstream output(output_path);
    if (!output) {
        std::cerr << "Cannot open output file '" << output_path << "'.\n";
        return 1;
    }

    id_map node_ids;
    id_map predicate_ids;
    std::string line;
    uint64_t line_number = 0;
    uint64_t triple_count = 0;

    try {
        while (std::getline(input, line)) {
            ++line_number;
            auto parsed = cgd::rdf::ntriples::parse_line(line);
            if (parsed.kind == cgd::rdf::ntriples::line_kind::blank) {
                continue;
            }
            if (parsed.kind == cgd::rdf::ntriples::line_kind::invalid) {
                std::cerr << input_path << ':' << line_number << ':' << parsed.column << ": " << parsed.message << '\n';
                return 1;
            }

            const auto subject = get_id(parsed.terms[0], node_ids);
            const auto predicate = get_id(parsed.terms[1], predicate_ids);
            const auto object = get_id(parsed.terms[2], node_ids);
            output << subject << ' ' << predicate << ' ' << object << '\n';
            if (!output) {
                throw std::runtime_error("failed while writing output file '" + output_path + "'");
            }
            ++triple_count;
        }
        if (!input.eof()) {
            throw std::runtime_error("failed while reading input file '" + input_path + "'");
        }

        output.close();
        if (!output) {
            throw std::runtime_error("failed while writing output file '" + output_path + "'");
        }
        write_mapping(output_path + ".SO", node_ids);
        write_mapping(output_path + ".P", predicate_ids);
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }

    std::cout << "Converted " << triple_count << " triples (" << node_ids.size() << " subject/object terms, "
              << predicate_ids.size() << " predicates).\n";
    std::cout << "Triples: " << output_path << '\n';
    std::cout << "Mappings: " << output_path << ".SO, " << output_path << ".P\n";
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    if (argc != 3) {
        std::cerr << "Usage: " << argv[0] << " <input.nt> <output.dat>\n";
        return 2;
    }
    return convert(argv[1], argv[2]);
}
