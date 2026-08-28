#include <algorithm>
#include <cstdint>
#include <initializer_list>
#include <unordered_map>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include <cgd/cltj/index/compact.hpp>
#include <cgd/cltj/query/iterator.hpp>
#include <cgd/ltj/algorithm.hpp>
#include <cgd/ltj/join.hpp>
#include <cgd/ltj/traits.hpp>
#include <cgd/ltj/veo/adaptive.hpp>

namespace {

class relation_cursor {
  public:
    using var_type = uint8_t;
    using value_type = uint64_t;
    using size_type = uint64_t;
    using row_type = std::unordered_map<var_type, value_type>;

  private:
    std::vector<var_type> m_variables;
    std::vector<row_type> m_rows;
    std::unordered_map<var_type, value_type> m_bindings;

    std::vector<value_type> candidates(var_type variable) const {
        std::vector<value_type> values;
        for (const auto& row : m_rows) {
            bool matches = true;
            for (const auto& binding : m_bindings) {
                const auto found = row.find(binding.first);
                if (found == row.end() || found->second != binding.second) {
                    matches = false;
                    break;
                }
            }
            if (matches) {
                values.push_back(row.at(variable));
            }
        }
        std::sort(values.begin(), values.end());
        values.erase(std::unique(values.begin(), values.end()), values.end());
        return values;
    }

  public:
    relation_cursor(std::initializer_list<var_type> variables, std::initializer_list<row_type> rows)
        : m_variables(variables), m_rows(rows) {}

    bool is_empty() const {
        return m_rows.empty();
    }

    bool in_last_level() const {
        size_type unbound = 0;
        for (const auto variable : m_variables) {
            unbound += m_bindings.count(variable) == 0 ? 1 : 0;
        }
        return unbound == 1;
    }

    std::vector<value_type> seek_all(var_type variable) const {
        return candidates(variable);
    }

    value_type leap(var_type variable) const {
        const auto values = candidates(variable);
        return values.empty() ? 0 : values.front();
    }

    value_type leap(var_type variable, value_type lower_bound) const {
        const auto values = candidates(variable);
        const auto found = std::lower_bound(values.begin(), values.end(), lower_bound);
        return found == values.end() ? 0 : *found;
    }

    void leap_done() {}

    void down(var_type variable, value_type value) {
        m_bindings[variable] = value;
    }

    void up(var_type variable) {
        m_bindings.erase(variable);
    }

    size_type interval_length(var_type variable) const {
        return candidates(variable).size();
    }
};

class fixed_ordering {
  public:
    using var_type = relation_cursor::var_type;
    using size_type = uint64_t;

  private:
    std::vector<var_type> m_variables;
    size_type m_position = 0;

  public:
    fixed_ordering(std::initializer_list<var_type> variables) : m_variables(variables) {}

    var_type next() {
        return m_variables[m_position++];
    }

    void down() {}
    void up() {}

    void done() {
        --m_position;
    }

    size_type size() const {
        return m_variables.size();
    }
};

template <class Tuple> class tuple_sink {
  public:
    std::vector<Tuple> tuples;

    void add(const Tuple& tuple) {
        tuples.push_back(tuple);
    }

    std::size_t size() const {
        return tuples.size();
    }
};

} // namespace

TEST_CASE("LTJ join kernel intersects cursors and restores state", "[ltj][join]") {
    constexpr uint8_t x = 0;
    constexpr uint8_t y = 1;

    std::vector<relation_cursor> cursors{
        relation_cursor{{x, y}, {{{x, 1}, {y, 10}}, {{x, 1}, {y, 11}}, {{x, 2}, {y, 20}}}},
        relation_cursor{{y}, {{{y, 11}}, {{y, 20}}}},
    };
    using kernel_type = cgd::ltj::join_kernel<relation_cursor, fixed_ordering>;
    kernel_type::var_to_cursors_type variable_cursors{{x, {0}}, {y, {0, 1}}};
    fixed_ordering ordering{x, y};
    kernel_type kernel(cursors, variable_cursors, ordering);

    const std::vector<kernel_type::tuple_type> expected{
        {{x, 1}, {y, 11}},
        {{x, 2}, {y, 20}},
    };

    tuple_sink<kernel_type::tuple_type> results;
    kernel.join(results);
    REQUIRE(results.tuples == expected);

    tuple_sink<kernel_type::tuple_type> sorted_results;
    kernel.join_sorted(sorted_results);
    REQUIRE(sorted_results.tuples == expected);

    tuple_sink<kernel_type::tuple_type> limited_results;
    kernel.join(limited_results, 1);
    REQUIRE(limited_results.tuples == std::vector<kernel_type::tuple_type>{expected.front()});

    tuple_sink<kernel_type::tuple_type> results_after_limit;
    kernel.join(results_after_limit);
    REQUIRE(results_after_limit.tuples == expected);
}

TEST_CASE("LTJ algorithms rebuild runtime bindings after copy and move", "[ltj][join][copy][move]") {
    std::vector<cgd::rdf::triple> data{{1, 1, 2}, {2, 1, 3}, {2, 1, 4}};
    cgd::cltj::index index(data);

    cgd::ltj::triple_pattern first;
    first.var_s(0);
    first.const_p(1);
    first.var_o(1);
    cgd::ltj::triple_pattern second;
    second.var_s(1);
    second.const_p(1);
    second.var_o(2);
    std::vector<cgd::ltj::triple_pattern> query{first, second};

    using iterator_type = cgd::cltj::iterator<cgd::cltj::index, uint8_t, uint64_t>;
    using ordering_type = cgd::ltj::veo::adaptive<iterator_type, cgd::ltj::util::trait_size>;
    using algorithm_type = cgd::ltj::algorithm<iterator_type, ordering_type>;
    using sink_type = tuple_sink<algorithm_type::tuple_type>;

    const auto execute = [](algorithm_type& algorithm) {
        sink_type results;
        algorithm.join(results);
        return results.tuples;
    };

    algorithm_type original(&query, &index);
    const auto expected = execute(original);

    algorithm_type copied(original);
    REQUIRE(execute(copied) == expected);

    algorithm_type copy_assigned;
    copy_assigned = original;
    REQUIRE(execute(copy_assigned) == expected);

    algorithm_type moved(std::move(copied));
    REQUIRE(execute(moved) == expected);

    algorithm_type move_assigned;
    move_assigned = std::move(copy_assigned);
    REQUIRE(execute(move_assigned) == expected);
}
