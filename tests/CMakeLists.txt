add_executable(compact-graph-dbs-tests
    index_tests.cpp
    ring_descent_tests.cpp
    rpq_automaton_tests.cpp
    rpq_algorithm_tests.cpp
    rpq_differential_tests.cpp
    rpq_query_driver_tests.cpp)

target_include_directories(compact-graph-dbs-tests PRIVATE
    ${CMAKE_SOURCE_DIR}/src/bench)

target_link_libraries(compact-graph-dbs-tests PRIVATE
    Catch2::Catch2WithMain
    sdsl
    divsufsort
    divsufsort64
    adaptive::adaptive
    compact_graph_dbs_rpq
    compact_graph_dbs_compile_options)

set_target_properties(compact-graph-dbs-tests PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/tests)

list(APPEND CMAKE_MODULE_PATH ${Catch2_SOURCE_DIR}/extras)
include(Catch)
catch_discover_tests(compact-graph-dbs-tests
    DISCOVERY_MODE PRE_TEST
    ADD_TAGS_AS_LABELS)
