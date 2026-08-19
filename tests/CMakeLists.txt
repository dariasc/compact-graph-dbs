add_executable(compact-graph-dbs-tests index_tests.cpp)

target_link_libraries(compact-graph-dbs-tests PRIVATE
    Catch2::Catch2WithMain
    sdsl
    divsufsort
    divsufsort64
    adaptive::adaptive
    compact_graph_dbs_compile_options)

set_target_properties(compact-graph-dbs-tests PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/tests)

list(APPEND CMAKE_MODULE_PATH ${Catch2_SOURCE_DIR}/extras)
include(Catch)
catch_discover_tests(compact-graph-dbs-tests
    DISCOVERY_MODE PRE_TEST
    ADD_TAGS_AS_LABELS)
