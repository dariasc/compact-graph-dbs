#include <variant>

#include <catch2/catch_test_macros.hpp>

#include <cgd/crpq/query.hpp>

TEST_CASE("CRPQ queries contain triple and path patterns", "[crpq][query]") {
    cgd::ltj::triple_pattern triple;
    triple.var_s(0);
    triple.const_p(1);
    triple.var_o(1);

    cgd::crpq::path_pattern path{{1, true}, "(<p>/<q>)+", {2, true}};
    cgd::crpq::query query{triple, path};

    REQUIRE(std::holds_alternative<cgd::ltj::triple_pattern>(query[0]));
    REQUIRE(std::holds_alternative<cgd::crpq::path_pattern>(query[1]));

    const auto& stored_path = std::get<cgd::crpq::path_pattern>(query[1]);
    REQUIRE(stored_path.s_is_variable());
    REQUIRE(stored_path.o_is_variable());
    REQUIRE(stored_path.term_s.value == 1);
    REQUIRE(stored_path.term_o.value == 2);
    REQUIRE(stored_path.expression == "(<p>/<q>)+");
}
