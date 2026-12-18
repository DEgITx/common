# Build options of libdegitx.
#
# When libdegitx is the top-level project (its own development and CI), tests are on and warnings
# are errors. As a subproject (add_subdirectory from a consumer) everything optional is off, so
# a consumer gets only the libraries and none of libdegitx's test/bench dependencies.

include_guard(GLOBAL)

option(DEGITX_BUILD_TESTS "Build GTest unit tests and fuzz corpus replay tests" ${PROJECT_IS_TOP_LEVEL})
option(DEGITX_BUILD_BENCH "Build Google Benchmark executables (meant for release builds)" OFF)
option(DEGITX_BUILD_FUZZ "Build libFuzzer targets (Clang only)" OFF)
option(DEGITX_WARNINGS_AS_ERRORS "Treat compiler warnings as errors" ${PROJECT_IS_TOP_LEVEL})
option(DEGITX_CLANG_TIDY "Run clang-tidy on library components while building" OFF)
# Install rules and the find_package(degitx) package (ADR 0019). Off as a subproject: a consumer
# that embeds libdegitx and installs targets linking it turns this on, because its export set then
# references libdegitx's targets.
option(DEGITX_INSTALL "Generate install rules and the degitx CMake package" ${PROJECT_IS_TOP_LEVEL})
# Experimental (ADR 0020): every component in one shared library, degitx, instead of one static
# library each. It proves the DEGITX_API markup of the headers (<degitx/core/export.hpp>); it has
# no install rules yet.
option(DEGITX_SHARED "Build libdegitx as one shared library (experimental)" OFF)

set(DEGITX_SANITIZE "" CACHE STRING
    "Sanitizers for all degitx targets: a list of address, undefined, thread")
set(DEGITX_FUZZ_SECONDS "30" CACHE STRING
    "How long each fuzz target runs when executed through ctest (DEGITX_BUILD_FUZZ=ON)")

# Optional external dependencies. Each one enables the component that wraps it.
option(DEGITX_WITH_OPENSSL "Build the tls component (requires OpenSSL)" OFF)
option(DEGITX_WITH_ZLIB "Build the compress component (requires zlib)" OFF)
option(DEGITX_WITH_SQLITE "Build the sqlite component (requires SQLite with FTS5)" OFF)

if(DEGITX_BUILD_FUZZ AND NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    message(FATAL_ERROR "DEGITX_BUILD_FUZZ requires Clang (libFuzzer)")
endif()

if(DEGITX_SHARED AND DEGITX_INSTALL)
    message(FATAL_ERROR "DEGITX_SHARED has no install rules yet: configure with -DDEGITX_INSTALL=OFF")
endif()

if("thread" IN_LIST DEGITX_SANITIZE AND "address" IN_LIST DEGITX_SANITIZE)
    message(FATAL_ERROR "DEGITX_SANITIZE: 'thread' cannot be combined with 'address'")
endif()
