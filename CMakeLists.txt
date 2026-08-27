cmake_minimum_required(VERSION 3.20)

set(CMAKE_OSX_ARCHITECTURES x86_64)

project(compact-graph-dbs LANGUAGES CXX)

if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE "Release" CACHE STRING "Build type" FORCE)
endif()

set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

include(CheckCXXCompilerFlag)

add_library(compact_graph_dbs_compile_options INTERFACE)
target_compile_features(compact_graph_dbs_compile_options INTERFACE cxx_std_17)

function(target_add_cxx_compiler_flag_if_supported target flag)
    string(MAKE_C_IDENTIFIER "${flag}" flag_id)
    check_cxx_compiler_flag("${flag}" "HAVE_CXX_FLAG_${flag_id}")
    if(HAVE_CXX_FLAG_${flag_id})
        target_compile_options(${target} INTERFACE "$<$<COMPILE_LANGUAGE:CXX>:${flag}>")
    endif()
endfunction()

function(target_add_release_cxx_compiler_flag_if_supported target flag)
    string(MAKE_C_IDENTIFIER "${flag}" flag_id)
    check_cxx_compiler_flag("${flag}" "HAVE_CXX_RELEASE_FLAG_${flag_id}")
    if(HAVE_CXX_RELEASE_FLAG_${flag_id})
        target_compile_options(${target} INTERFACE "$<$<AND:$<COMPILE_LANGUAGE:CXX>,$<CONFIG:Release>>:${flag}>")
    endif()
endfunction()

target_add_cxx_compiler_flag_if_supported(compact_graph_dbs_compile_options "-fpermissive")

if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    target_add_cxx_compiler_flag_if_supported(compact_graph_dbs_compile_options "-Wall")
    target_add_cxx_compiler_flag_if_supported(compact_graph_dbs_compile_options "-Wextra")
elseif(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    target_add_cxx_compiler_flag_if_supported(compact_graph_dbs_compile_options "-stdlib=libc++")
endif()

target_add_release_cxx_compiler_flag_if_supported(compact_graph_dbs_compile_options "-O3")
target_add_release_cxx_compiler_flag_if_supported(compact_graph_dbs_compile_options "-ffast-math")
target_add_release_cxx_compiler_flag_if_supported(compact_graph_dbs_compile_options "-funroll-loops")

option(ENABLE_SSE42 "Build with SSE4.2 instructions when the compiler supports them" ON)
if(ENABLE_SSE42)
    target_add_cxx_compiler_flag_if_supported(compact_graph_dbs_compile_options "-msse4.2")
endif()

set(COMPACT_GRAPH_DBS_SDSL_LITE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/external/sdsl-lite)
set(COMPACT_GRAPH_DBS_DIVSUFSORT_BUILD_DIR ${CMAKE_BINARY_DIR}/external/libdivsufsort)

set(CMAKE_POLICY_VERSION_MINIMUM 3.5)
set(BUILD_SHARED_LIBS OFF CACHE BOOL "Build bundled dependencies as static libraries" FORCE)
set(BUILD_EXAMPLES OFF CACHE BOOL "Do not build bundled dependency examples" FORCE)
set(BUILD_DIVSUFSORT64 ON CACHE BOOL "Build bundled libdivsufsort in 64-bit mode" FORCE)
add_subdirectory(${COMPACT_GRAPH_DBS_SDSL_LITE_DIR}/external/libdivsufsort
                 ${COMPACT_GRAPH_DBS_DIVSUFSORT_BUILD_DIR} EXCLUDE_FROM_ALL)

file(GLOB COMPACT_GRAPH_DBS_SDSL_SOURCES CONFIGURE_DEPENDS ${COMPACT_GRAPH_DBS_SDSL_LITE_DIR}/lib/*.cpp)
list(REMOVE_ITEM
    COMPACT_GRAPH_DBS_SDSL_SOURCES
    ${COMPACT_GRAPH_DBS_SDSL_LITE_DIR}/lib/structure_tree.cpp)

function(configure_sdsl_structure_tree output_file)
    set(PROJECT_SOURCE_DIR ${COMPACT_GRAPH_DBS_SDSL_LITE_DIR})
    configure_file(${COMPACT_GRAPH_DBS_SDSL_LITE_DIR}/lib/structure_tree.cpp.cmake ${output_file} @ONLY)
endfunction()

set(COMPACT_GRAPH_DBS_SDSL_STRUCTURE_TREE ${CMAKE_BINARY_DIR}/external/sdsl-lite/structure_tree.cpp)
configure_sdsl_structure_tree(${COMPACT_GRAPH_DBS_SDSL_STRUCTURE_TREE})

add_library(sdsl ${COMPACT_GRAPH_DBS_SDSL_SOURCES} ${COMPACT_GRAPH_DBS_SDSL_STRUCTURE_TREE})
set_target_properties(sdsl divsufsort divsufsort64 PROPERTIES EXPORT_COMPILE_COMMANDS OFF)
target_compile_features(sdsl PUBLIC cxx_std_11)
target_include_directories(sdsl
    SYSTEM PUBLIC
        ${COMPACT_GRAPH_DBS_SDSL_LITE_DIR}/include
        ${COMPACT_GRAPH_DBS_DIVSUFSORT_BUILD_DIR}/include
        ${COMPACT_GRAPH_DBS_SDSL_LITE_DIR}/external/libdivsufsort/include)
# TODO: hide compiler warnings from sdsl (eventually should add back)
target_compile_options(sdsl PRIVATE
    "$<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-w>")
target_link_libraries(sdsl PUBLIC divsufsort divsufsort64)

include_directories(${CMAKE_HOME_DIRECTORY}/include)

add_subdirectory(external/adaptive)
set(ABSL_BUILD_TESTING OFF CACHE BOOL "Do not build bundled Abseil tests" FORCE)
set(ABSL_PROPAGATE_CXX_STD ON CACHE BOOL "Use the parent project's C++ standard for Abseil" FORCE)
add_subdirectory(external/abseil-cpp EXCLUDE_FROM_ALL)

add_library(compact_graph_dbs_rpq STATIC
    src/query/rpq/automaton.cpp
    src/query/rpq/detail/nrgrep/bitmasks.cpp
    src/query/rpq/detail/nrgrep/parser.cpp
    src/query/rpq/detail/nrgrep/regular.cpp)
target_compile_features(compact_graph_dbs_rpq PUBLIC cxx_std_17)
target_include_directories(compact_graph_dbs_rpq
    PUBLIC include
    PRIVATE src/query/rpq/detail/nrgrep)
target_link_libraries(compact_graph_dbs_rpq
    PUBLIC sdsl absl::flat_hash_map
    PRIVATE compact_graph_dbs_compile_options)

option(BUILD_TESTING "Build the compact-graph-dbs test suite" OFF)
if(BUILD_TESTING)
    set(CATCH_INSTALL_DOCS OFF CACHE BOOL "" FORCE)
    set(CATCH_INSTALL_EXTRAS OFF CACHE BOOL "" FORCE)
    set(CATCH_DEVELOPMENT_BUILD OFF CACHE BOOL "" FORCE)
    add_subdirectory(external/Catch2 EXCLUDE_FROM_ALL)
    set_target_properties(Catch2 Catch2WithMain PROPERTIES EXPORT_COMPILE_COMMANDS OFF)
    enable_testing()
    add_subdirectory(tests)
endif()

# bench executables
function(add_compact_graph_dbs_bench_executable target source)
    add_executable(${target} ${source})
    target_link_libraries(${target} sdsl divsufsort divsufsort64 adaptive::adaptive)
    set_target_properties(${target} PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bench)
endfunction()

add_compact_graph_dbs_bench_executable(bench_build src/bench/bench_build.cpp)
add_compact_graph_dbs_bench_executable(bench_query src/bench/bench_query.cpp)
add_compact_graph_dbs_bench_executable(bench_update src/bench/bench_update.cpp)
add_compact_graph_dbs_bench_executable(bench_indels src/bench/bench_indels.cpp)
add_compact_graph_dbs_bench_executable(bench_rdf_build src/bench/bench_rdf_build.cpp)
add_compact_graph_dbs_bench_executable(bench_rdf_query src/bench/bench_rdf_query.cpp)
add_compact_graph_dbs_bench_executable(bench_rpq_query src/bench/bench_rpq_query.cpp)
target_link_libraries(bench_rpq_query compact_graph_dbs_rpq)

# cmd
add_executable(cmd_cltj src/cmd/cmd_cltj.cpp)
target_link_libraries(cmd_cltj sdsl divsufsort divsufsort64 adaptive::adaptive)
set_target_properties(cmd_cltj PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/cmd)

add_executable(cmd_cltj_rdf src/cmd/cmd_cltj_rdf.cpp)
target_link_libraries(cmd_cltj_rdf sdsl divsufsort divsufsort64 adaptive::adaptive)
set_target_properties(cmd_cltj_rdf PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/cmd)

get_property(COMPACT_GRAPH_DBS_TARGETS DIRECTORY PROPERTY BUILDSYSTEM_TARGETS)
foreach(target IN LISTS COMPACT_GRAPH_DBS_TARGETS)
    get_target_property(target_type ${target} TYPE)
    if(target_type STREQUAL "EXECUTABLE")
        target_link_libraries(${target} compact_graph_dbs_compile_options)
    endif()
endforeach()
