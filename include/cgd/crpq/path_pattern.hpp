#ifndef CGD_CRPQ_PATH_PATTERN_HPP
#define CGD_CRPQ_PATH_PATTERN_HPP

#include <string>
#include <utility>

#include <cgd/ltj/triple_pattern.hpp>

namespace cgd::crpq {

struct path_pattern {
    cgd::ltj::term_pattern term_s;
    std::string expression;
    cgd::ltj::term_pattern term_o;

    path_pattern(cgd::ltj::term_pattern subject, std::string path, cgd::ltj::term_pattern object)
        : term_s(subject), expression(std::move(path)), term_o(object) {}

    bool s_is_variable() const {
        return term_s.is_variable;
    }

    bool o_is_variable() const {
        return term_o.is_variable;
    }
};

} // namespace cgd::crpq

#endif // CGD_CRPQ_PATH_PATTERN_HPP
