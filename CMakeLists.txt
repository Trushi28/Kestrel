cmake_minimum_required(VERSION 3.22)
project(kestrel VERSION 0.1.0 LANGUAGES CXX)

# ── Compiler ─────────────────────────────────────────────────────────────────
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

set(CMAKE_CXX_FLAGS_RELEASE "-O3 -march=native -DNDEBUG")
set(CMAKE_CXX_FLAGS_DEBUG   "-g3 -fsanitize=address,undefined -fno-omit-frame-pointer")

# ── Library target (reused by bench + tests) ──────────────────────────────────
file(GLOB_RECURSE LIB_SOURCES src/*.cpp)
list(REMOVE_ITEM LIB_SOURCES "${CMAKE_SOURCE_DIR}/src/main.cpp")

add_library(kestrel_core STATIC ${LIB_SOURCES})
target_include_directories(kestrel_core PUBLIC include)
target_link_libraries(kestrel_core PUBLIC pthread)
target_compile_options(kestrel_core PRIVATE
  -Wall -Wextra -Wpedantic
  -Wno-unused-parameter
)

# ── Main executable ────────────────────────────────────────────────────────────
add_executable(kestrel src/main.cpp)
target_link_libraries(kestrel PRIVATE kestrel_core)

# ── Optional: Google Benchmark ────────────────────────────────────────────────
find_package(benchmark QUIET)
if(benchmark_FOUND)
  add_executable(kestrel_bench bench/bench.cpp)
  target_link_libraries(kestrel_bench PRIVATE kestrel_core benchmark::benchmark)
  message(STATUS "Google Benchmark found — bench target enabled")
endif()

# ── Optional: GTest ───────────────────────────────────────────────────────────
find_package(GTest QUIET)
if(GTest_FOUND)
  file(GLOB TEST_SOURCES tests/*.cpp)
  if(TEST_SOURCES)
    enable_testing()
    add_executable(kestrel_tests ${TEST_SOURCES})
    target_link_libraries(kestrel_tests PRIVATE kestrel_core GTest::gtest_main)
    include(GoogleTest)
    gtest_discover_tests(kestrel_tests)
    message(STATUS "GTest found — test target enabled")
  else()
    message(STATUS "GTest found but tests/ is empty — skipping test target")
  endif()
endif()

message(STATUS "Build type : ${CMAKE_BUILD_TYPE}")
message(STATUS "CXX flags  : ${CMAKE_CXX_FLAGS_${CMAKE_BUILD_TYPE}}")
