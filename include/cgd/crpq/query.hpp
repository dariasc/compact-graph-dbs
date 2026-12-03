#ifndef CGD_CRPQ_QUERY_HPP
#define CGD_CRPQ_QUERY_HPP

#include <variant>
#include <vector>

#include <cgd/crpq/path_pattern.hpp>
#include <cgd/ltj/triple_pattern.hpp>

namespace cgd::crpq {

using pattern = std::variant<cgd::ltj::triple_pattern, path_pattern>;
using query = std::vector<pattern>;

} // namespace cgd::crpq

#endif // CGD_CRPQ_QUERY_HPP
