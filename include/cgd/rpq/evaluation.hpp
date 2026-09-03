#ifndef CGD_RPQ_EVALUATION_HPP
#define CGD_RPQ_EVALUATION_HPP

namespace cgd::rpq {

enum class direction { forward, backward };

enum class evaluation { nodewise, selective, batched };

enum class reachability_mode { unidirectional, bidirectional };

} // namespace cgd::rpq

#endif // CGD_RPQ_EVALUATION_HPP
