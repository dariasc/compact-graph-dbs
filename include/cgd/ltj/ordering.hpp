#ifndef CGD_LTJ_ORDERING_HPP
#define CGD_LTJ_ORDERING_HPP

namespace cgd::ltj {

// Customization point for variable-ordering policies used by join_kernel.
// Existing VEO implementations satisfy this adapter directly.
template <class Ordering> struct ordering_traits {
    using ordering_type = Ordering;

    static auto next(ordering_type& ordering) {
        return ordering.next();
    }

    static void down(ordering_type& ordering) {
        ordering.down();
    }

    static void up(ordering_type& ordering) {
        ordering.up();
    }

    static void done(ordering_type& ordering) {
        ordering.done();
    }

    static auto size(ordering_type& ordering) {
        return ordering.size();
    }
};

} // namespace cgd::ltj

#endif // CGD_LTJ_ORDERING_HPP
