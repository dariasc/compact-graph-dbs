list(APPEND CMAKE_MODULE_PATH ${Catch2_SOURCE_DIR}/extras)
include(Catch)

add_library(compact-graph-dbs-header-checks OBJECT
    headers/cltj.cpp
    headers/crpq.cpp
    headers/ltj.cpp
    headers/ring.cpp
    headers/rpq.cpp
    headers/rpq_session.cpp)
target_link_libraries(compact-graph-dbs-header-checks PRIVATE
    compact_graph_dbs_cltj
    compact_graph_dbs_crpq
    compact_graph_dbs_ring
    compact_graph_dbs_rpq
    compact_graph_dbs_project_options)

function(add_compact_graph_dbs_test target)
    add_executable(${target} ${ARGN})
    target_link_libraries(${target} PRIVATE
        Catch2::Catch2WithMain
        compact_graph_dbs_project_options)
    set_target_properties(${target} PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/tests)
    catch_discover_tests(${target}
        DISCOVERY_MODE PRE_TEST
        ADD_TAGS_AS_LABELS)
endfunction()

add_compact_graph_dbs_test(compact-graph-dbs-index-tests
    index/index_tests.cpp
    ring/ring_descent_tests.cpp
    ring/multiary_bwt_tests.cpp
    ring/compressed_byte_rank_tests.cpp)
target_include_directories(compact-graph-dbs-index-tests PRIVATE support)
target_link_libraries(compact-graph-dbs-index-tests PRIVATE
    compact_graph_dbs_cltj
    compact_graph_dbs_ring)

add_compact_graph_dbs_test(compact-graph-dbs-wavelet-intersect-tests
    ring/wavelet_intersect_tests.cpp)
target_link_libraries(compact-graph-dbs-wavelet-intersect-tests PRIVATE
    compact_graph_dbs_ring)

add_compact_graph_dbs_test(compact-graph-dbs-ltj-tests
    ltj/join_tests.cpp)
target_link_libraries(compact-graph-dbs-ltj-tests PRIVATE compact_graph_dbs_cltj)

add_compact_graph_dbs_test(compact-graph-dbs-rpq-tests
    rpq/automaton_tests.cpp
    rpq/algorithm_tests.cpp
    rpq/differential_tests.cpp
    rpq/session_tests.cpp)
target_include_directories(compact-graph-dbs-rpq-tests PRIVATE support)
target_link_libraries(compact-graph-dbs-rpq-tests PRIVATE compact_graph_dbs_rpq)

add_compact_graph_dbs_test(compact-graph-dbs-crpq-tests
    crpq/algorithm_tests.cpp
    crpq/query_tests.cpp)
target_link_libraries(compact-graph-dbs-crpq-tests PRIVATE compact_graph_dbs_crpq)

add_compact_graph_dbs_test(compact-graph-dbs-benchmark-tests
    benchmarks/crpq_query_driver_tests.cpp
    benchmarks/rpq_query_driver_tests.cpp)
target_include_directories(compact-graph-dbs-benchmark-tests PRIVATE
    ${CMAKE_SOURCE_DIR}/benchmarks)
target_link_libraries(compact-graph-dbs-benchmark-tests PRIVATE
    compact_graph_dbs_core
    compact_graph_dbs_crpq)

add_compact_graph_dbs_test(compact-graph-dbs-rdf-tests
    rdf/ntriples_tests.cpp)
target_link_libraries(compact-graph-dbs-rdf-tests PRIVATE compact_graph_dbs_core)
