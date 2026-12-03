#ifndef RDF_TYPES_HPP
#define RDF_TYPES_HPP

#include <array>
#include <cstdint>
#include <string>

namespace rdf {

using spo_triple = std::array<uint32_t, 3>;
using user_triple = std::array<std::string, 3>;

enum state_type { s = 0, p = 1, o = 2 };

} // namespace rdf

#endif // RDF_TYPES_HPP
