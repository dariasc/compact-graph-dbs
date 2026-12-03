#ifndef CGD_RDF_TYPES_HPP
#define CGD_RDF_TYPES_HPP

#include <array>
#include <cstdint>
#include <string>

namespace cgd::rdf {

using triple = std::array<uint32_t, 3>;
using string_triple = std::array<std::string, 3>;

enum state_type { s = 0, p = 1, o = 2 };

} // namespace rdf

#endif // CGD_RDF_TYPES_HPP
