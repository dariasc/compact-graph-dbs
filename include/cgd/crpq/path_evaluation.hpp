#ifndef CGD_CRPQ_PATH_EVALUATION_HPP
#define CGD_CRPQ_PATH_EVALUATION_HPP

namespace cgd::crpq {

// Controls when an RPQ with two variable endpoints starts traversing.
// Lazy waits until one endpoint is bound and the other is selected by the
// join. Eager performs an existence check while binding the first endpoint.
enum class path_evaluation { lazy, eager };

} // namespace cgd::crpq

#endif // CGD_CRPQ_PATH_EVALUATION_HPP
