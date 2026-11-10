#ifndef CGD_CRPQ_PATH_EVALUATION_HPP
#define CGD_CRPQ_PATH_EVALUATION_HPP

namespace cgd::crpq {

// Deprecated: CRPQ path execution is now unified streaming with predicate guard galloping.
// Both lazy and eager options default to streaming execution.
enum class path_evaluation { lazy, eager };

enum class execution_strategy {
    streaming,   // Unified streaming with dynamic galloping (default)
    table_join,  // Upfront RPQ materialization using 2-bitvector select tables joined via LTJ
    post_verify  // BGP triples evaluated first via LTJ, RPQ paths verified/expanded at the end
};

} // namespace cgd::crpq

#endif // CGD_CRPQ_PATH_EVALUATION_HPP
