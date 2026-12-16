cmake_minimum_required(VERSION 3.25)

project(degitx_common
    VERSION 0.1.0
    DESCRIPTION "Cross-platform C++20 library of reusable primitives"
    HOMEPAGE_URL "https://github.com/DEgITx/common"
    LANGUAGES CXX)

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")
include(DegitxOptions)
include(DegitxCompiler)
include(DegitxComponent)
include(DegitxInstall)

# Generated headers live in the build tree, never in src/.
set(DEGITX_GENERATED_DIR "${PROJECT_BINARY_DIR}/generated")
set(DEGITX_HAS_TLS ${DEGITX_WITH_OPENSSL})
set(DEGITX_HAS_COMPRESS ${DEGITX_WITH_ZLIB})
set(DEGITX_HAS_SQLITE ${DEGITX_WITH_SQLITE})
configure_file(cmake/config.hpp.in "${DEGITX_GENERATED_DIR}/degitx/config.hpp" @ONLY)

# A shared build on Windows: executables find degitx.dll only beside them or on PATH, so every
# test, benchmark and fuzz replay goes to one directory with it. A consumer chooses its own layout.
if(DEGITX_SHARED AND WIN32 AND PROJECT_IS_TOP_LEVEL AND NOT DEFINED CMAKE_RUNTIME_OUTPUT_DIRECTORY)
    set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}/bin")
endif()

add_subdirectory(src)

if(DEGITX_BUILD_TESTS OR DEGITX_BUILD_BENCH OR DEGITX_BUILD_FUZZ)
    enable_testing()
endif()

if(DEGITX_BUILD_TESTS)
    find_package(GTest CONFIG REQUIRED)
    include(GoogleTest)
    add_subdirectory(tests)
endif()

if(DEGITX_BUILD_BENCH)
    find_package(benchmark CONFIG REQUIRED)
    add_subdirectory(bench)
endif()

if(DEGITX_BUILD_TESTS OR DEGITX_BUILD_FUZZ)
    add_subdirectory(fuzz)
endif()

if(PROJECT_IS_TOP_LEVEL)
    message(STATUS "degitx: system=${DEGITX_SYSTEM} compiler=${CMAKE_CXX_COMPILER_ID} "
                   "${CMAKE_CXX_COMPILER_VERSION} tests=${DEGITX_BUILD_TESTS} "
                   "bench=${DEGITX_BUILD_BENCH} fuzz=${DEGITX_BUILD_FUZZ} tidy=${DEGITX_CLANG_TIDY} "
                   "shared=${DEGITX_SHARED} "
                   "sanitize='${DEGITX_SANITIZE}'")
endif()
