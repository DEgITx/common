# A consumer of the installed package (ADR 0019), built by the install.consumer test
# (tests/CMakeLists.txt) against the prefix the install.stage test filled. It proves that the
# package is found and versioned, that the exported targets carry everything a link needs, and
# that every installed header compiles from <prefix>/include alone.
cmake_minimum_required(VERSION 3.25)
project(degitx_install_consumer LANGUAGES CXX)

if(NOT DEFINED DEGITX_TEST_PREFIX)
    message(FATAL_ERROR "DEGITX_TEST_PREFIX: the prefix the package was installed to")
endif()

# Both must be refused before any target is imported.
find_package(degitx 99 CONFIG QUIET)
if(degitx_FOUND)
    message(FATAL_ERROR "find_package(degitx 99) accepted version ${degitx_VERSION}")
endif()
find_package(degitx CONFIG QUIET COMPONENTS no_such_component)
if(degitx_FOUND)
    message(FATAL_ERROR "find_package(degitx COMPONENTS no_such_component) succeeded")
endif()

find_package(degitx 0.1 CONFIG REQUIRED COMPONENTS core sys json crypto net common
             OPTIONAL_COMPONENTS tls compress)
cmake_path(IS_PREFIX DEGITX_TEST_PREFIX "${degitx_DIR}" NORMALIZE from_test_prefix)
if(NOT from_test_prefix)
    message(FATAL_ERROR "degitx was found in ${degitx_DIR}, not under ${DEGITX_TEST_PREFIX}")
endif()

# The include directory of the imported targets is <prefix>/include and nothing else. CMake
# exports a file set's directory as $<BUILD_INTERFACE:...>, which is true for an imported target.
get_target_property(include_dirs degitx::core INTERFACE_INCLUDE_DIRECTORIES)
cmake_path(SET expected_include NORMALIZE "${DEGITX_TEST_PREFIX}/include")
foreach(dir IN LISTS include_dirs)
    string(REGEX REPLACE "^\\$<BUILD_INTERFACE:(.*)>$" "\\1" dir "${dir}")
    cmake_path(SET dir NORMALIZE "${dir}")
    if(NOT dir STREQUAL expected_include)
        message(FATAL_ERROR "degitx::core exports the include directory ${dir}")
    endif()
endforeach()

# What was installed: public headers only, none of which reaches a private or third-party one.
file(GLOB_RECURSE headers RELATIVE "${expected_include}" "${expected_include}/*")
if(NOT "degitx/config.hpp" IN_LIST headers OR NOT "degitx/core/result.hpp" IN_LIST headers)
    message(FATAL_ERROR "headers missing from ${expected_include}: ${headers}")
endif()
set(all_headers_unit "")
foreach(header IN LISTS headers)
    if(NOT header MATCHES "^degitx/.+\\.hpp$" OR header MATCHES "/platform/")
        message(FATAL_ERROR "installed file that is not a public header: ${header}")
    endif()
    file(STRINGS "${expected_include}/${header}" third_party REGEX "#[ \t]*include[ \t]*<(openssl|zlib)")
    if(third_party)
        message(FATAL_ERROR "installed header ${header} includes a dependency's header: ${third_party}")
    endif()
    string(APPEND all_headers_unit "#include <${header}>\n")
endforeach()
file(CONFIGURE OUTPUT "${PROJECT_BINARY_DIR}/all_headers.cpp" CONTENT "${all_headers_unit}")
set(header_units "${PROJECT_BINARY_DIR}/all_headers.cpp")

# Windows consumers often include <windows.h> without NOMINMAX, which makes min and max
# function-like macros. Every header has to survive that: (std::min)(a, b),
# (std::numeric_limits<T>::max)(), members declared as (min)(). librats is such a consumer.
if(WIN32)
    file(CONFIGURE OUTPUT "${PROJECT_BINARY_DIR}/all_headers_windows.cpp"
         CONTENT "#undef NOMINMAX\n#include <windows.h>\n${all_headers_unit}")
    list(APPEND header_units "${PROJECT_BINARY_DIR}/all_headers_windows.cpp")
endif()

add_executable(degitx_install_consumer main.cpp ${header_units})
target_link_libraries(degitx_install_consumer PRIVATE degitx::common)
