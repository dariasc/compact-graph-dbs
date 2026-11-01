#ifndef CGD_CRPQ_PATH_EVALUATION_HPP
#define CGD_CRPQ_PATH_EVALUATION_HPP

namespace cgd::crpq {

// Deprecated: CRPQ path execution is now unified streaming with predicate guard galloping.
// Both lazy and eager options default to streaming execution.
enum class path_evaluation { lazy, eager };

} // namespace cgd::crpq

#endif // CGD_CRPQ_PATH_EVALUATION_HPP
