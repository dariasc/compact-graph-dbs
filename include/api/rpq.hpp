#ifndef API_RPQ_HPP
#define API_RPQ_HPP

#include <query/rpq/rpq_algorithm.hpp>

namespace rpq {

template <class Index> using regular_path_algorithm = rpq_algorithm<Index>;

} // namespace rpq

#endif // API_RPQ_HPP
