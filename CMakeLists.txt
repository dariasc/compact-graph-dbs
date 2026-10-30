cmake_minimum_required(VERSION 3.20)

set(CMAKE_OSX_ARCHITECTURES x86_64)

project(compact-graph-dbs LANGUAGES CXX C)
include(GNUInstallDirs)
set(CMAKE_INSTALL_INCLUDEDIR "include" CACHE STRING "" FORCE)

if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE "Release" CACHE STRING "Build type" FORCE)
endif()

set(CMAKE_CXX_EXTENSIONS OFF)

include(CheckCXXCompilerFlag)

add_library(compact_graph_dbs_project_options INTERFACE)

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

target_add_cxx_compiler_flag_if_supported(compact_graph_dbs_project_options "-fpermissive")

if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    target_add_cxx_compiler_flag_if_supported(compact_graph_dbs_project_options "-Wall")
    target_add_cxx_compiler_flag_if_supported(compact_graph_dbs_project_options "-Wextra")
elseif(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    target_add_cxx_compiler_flag_if_supported(compact_graph_dbs_project_options "-stdlib=libc++")
endif()

target_add_release_cxx_compiler_flag_if_supported(compact_graph_dbs_project_options "-O3")
target_add_release_cxx_compiler_flag_if_supported(compact_graph_dbs_project_options "-ffast-math")
target_add_release_cxx_compiler_flag_if_supported(compact_graph_dbs_project_options "-funroll-loops")

option(ENABLE_SSE42 "Build with SSE4.2 instructions when the compiler supports them" ON)
if(ENABLE_SSE42)
    target_add_cxx_compiler_flag_if_supported(compact_graph_dbs_project_options "-msse4.2")
endif()

set(COMPACT_GRAPH_DBS_SDSL_LITE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/external/sdsl-lite)
set(COMPACT_GRAPH_DBS_DIVSUFSORT_BUILD_DIR ${CMAKE_BINARY_DIR}/external/libdivsufsort)

option(BUILD_TESTING "Build the compact-graph-dbs test suite" OFF)
include(CTest)

# Keep vendored implementation files out of the database clangd uses for
# first-party header inference.
set(CMAKE_EXPORT_COMPILE_COMMANDS OFF)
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

add_subdirectory(external/adaptive)
set(ABSL_BUILD_TESTING OFF CACHE BOOL "Do not build bundled Abseil tests" FORCE)
set(ABSL_PROPAGATE_CXX_STD ON CACHE BOOL "Use the parent project's C++ standard for Abseil" FORCE)
add_subdirectory(external/abseil-cpp EXCLUDE_FROM_ALL)

set(SAVED_BUILD_TESTING ${BUILD_TESTING})
set(BUILD_TESTING OFF)
set(BINFUSE_TEST OFF CACHE BOOL "" FORCE)
set(BINFUSE_BENCH OFF CACHE BOOL "" FORCE)
add_subdirectory(external/binfuse EXCLUDE_FROM_ALL)
set(BUILD_TESTING ${SAVED_BUILD_TESTING})

if(BUILD_TESTING)
    set(CATCH_INSTALL_DOCS OFF CACHE BOOL "" FORCE)
    set(CATCH_INSTALL_EXTRAS OFF CACHE BOOL "" FORCE)
    set(CATCH_DEVELOPMENT_BUILD OFF CACHE BOOL "" FORCE)
    add_subdirectory(external/Catch2 EXCLUDE_FROM_ALL)
endif()

set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

add_library(mum_hash INTERFACE)
target_include_directories(mum_hash INTERFACE
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/external/mum-hash>
    $<INSTALL_INTERFACE:include>)

add_library(compact_graph_dbs_core INTERFACE)
add_library(compact_graph_dbs::core ALIAS compact_graph_dbs_core)
target_compile_features(compact_graph_dbs_core INTERFACE cxx_std_20)
target_include_directories(compact_graph_dbs_core INTERFACE
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>)
target_link_libraries(compact_graph_dbs_core INTERFACE sdsl binfuse absl::hash mum_hash)

add_library(compact_graph_dbs_ltj INTERFACE)
add_library(compact_graph_dbs::ltj ALIAS compact_graph_dbs_ltj)
target_link_libraries(compact_graph_dbs_ltj INTERFACE
    compact_graph_dbs_core
    absl::inlined_vector)

add_library(compact_graph_dbs_cltj INTERFACE)
add_library(compact_graph_dbs::cltj ALIAS compact_graph_dbs_cltj)
target_link_libraries(compact_graph_dbs_cltj INTERFACE
    compact_graph_dbs_ltj
    adaptive::adaptive)

add_library(compact_graph_dbs_ring INTERFACE)
add_library(compact_graph_dbs::ring ALIAS compact_graph_dbs_ring)
target_link_libraries(compact_graph_dbs_ring INTERFACE compact_graph_dbs_ltj)

add_library(compact_graph_dbs_rpq STATIC
    src/rpq/automaton.cpp
    src/rpq/parser/bitmasks.cpp
    src/rpq/parser/parser.cpp
    src/rpq/parser/regular.cpp)
add_library(compact_graph_dbs::rpq ALIAS compact_graph_dbs_rpq)
target_include_directories(compact_graph_dbs_rpq
    PRIVATE src/rpq/parser)
target_link_libraries(compact_graph_dbs_rpq
    PUBLIC
        compact_graph_dbs_cltj
        compact_graph_dbs_ring
        absl::flat_hash_map
        absl::flat_hash_set
    PRIVATE compact_graph_dbs_project_options)

add_library(compact_graph_dbs_crpq INTERFACE)
add_library(compact_graph_dbs::crpq ALIAS compact_graph_dbs_crpq)
target_link_libraries(compact_graph_dbs_crpq INTERFACE
    compact_graph_dbs_ltj
    compact_graph_dbs_rpq)

if(BUILD_TESTING)
    enable_testing()
    add_subdirectory(tests)
endif()

option(BUILD_BENCHMARKS "Build benchmark executables" ON)
option(BUILD_TOOLS "Build data conversion tools" ON)

function(add_compact_graph_dbs_bench_executable target source)
    add_executable(${target} ${source})
    target_link_libraries(${target} PRIVATE
        compact_graph_dbs_cltj
        compact_graph_dbs_ring
        compact_graph_dbs_project_options)
    set_target_properties(${target} PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bench)
endfunction()

if(BUILD_BENCHMARKS)
    add_compact_graph_dbs_bench_executable(bench_build benchmarks/bench_build.cpp)
    add_compact_graph_dbs_bench_executable(bench_query benchmarks/bench_query.cpp)
    add_compact_graph_dbs_bench_executable(bench_update benchmarks/bench_update.cpp)
    add_compact_graph_dbs_bench_executable(bench_indels benchmarks/bench_indels.cpp)
    add_compact_graph_dbs_bench_executable(bench_rdf_build benchmarks/bench_rdf_build.cpp)
    add_compact_graph_dbs_bench_executable(bench_rdf_query benchmarks/bench_rdf_query.cpp)
    add_compact_graph_dbs_bench_executable(bench_rpq_query benchmarks/bench_rpq_query.cpp)
    target_link_libraries(bench_rpq_query PRIVATE compact_graph_dbs_rpq)
    add_compact_graph_dbs_bench_executable(bench_crpq_query benchmarks/bench_crpq_query.cpp)
    target_link_libraries(bench_crpq_query PRIVATE compact_graph_dbs_crpq)
    add_compact_graph_dbs_bench_executable(bench_wdbench_paths benchmarks/bench_wdbench_paths.cpp)
    target_link_libraries(bench_wdbench_paths PRIVATE compact_graph_dbs_rpq)
    add_compact_graph_dbs_bench_executable(build_paths_filters benchmarks/build_paths_filters.cpp)
    target_link_libraries(build_paths_filters PRIVATE compact_graph_dbs_rpq)
    add_compact_graph_dbs_bench_executable(build_all_filters benchmarks/build_all_filters.cpp)
    target_link_libraries(build_all_filters PRIVATE compact_graph_dbs_crpq)
    add_compact_graph_dbs_bench_executable(bench_wdbench_bgp benchmarks/bench_wdbench_bgp.cpp)
    target_link_libraries(bench_wdbench_bgp PRIVATE compact_graph_dbs_crpq)
endif()

if(BUILD_TOOLS)
    add_executable(nt_to_ids tools/nt_to_ids.cpp)
    target_link_libraries(nt_to_ids PRIVATE
        compact_graph_dbs_core
        compact_graph_dbs_project_options
        absl::flat_hash_map)
    set_target_properties(nt_to_ids PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/tools)
endif()
