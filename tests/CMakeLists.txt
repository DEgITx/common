add_subdirectory(core)
add_subdirectory(sys)
add_subdirectory(log)
add_subdirectory(json)
add_subdirectory(bencode)
add_subdirectory(metrics)
add_subdirectory(crypto)
add_subdirectory(async)
add_subdirectory(net)
add_subdirectory(tls)
add_subdirectory(url)
add_subdirectory(compress)
add_subdirectory(http)
add_subdirectory(ws)

# The installed package (ADR 0019): install.stage installs this build into a prefix in the build
# tree, install.consumer builds and runs tests/install against it with the same compiler and
# dependency setup. Not for sanitizer or fuzz builds, whose libraries need the sanitizer runtime
# at the consumer's link, nor for cross builds, whose consumer cannot run here.
if(DEGITX_INSTALL AND NOT CMAKE_CROSSCOMPILING AND NOT DEGITX_SANITIZE AND NOT DEGITX_BUILD_FUZZ)
    set(_degitx_install_prefix "${PROJECT_BINARY_DIR}/install-test/prefix")
    add_test(NAME install.stage
             COMMAND "${CMAKE_COMMAND}" -DBUILD_DIR=${PROJECT_BINARY_DIR}
                     -DPREFIX=${_degitx_install_prefix} -DCONFIG=$<CONFIG>
                     -P "${CMAKE_CURRENT_SOURCE_DIR}/install/stage.cmake")
    set_tests_properties(install.stage PROPERTIES FIXTURES_SETUP degitx_installed LABELS install)

    # The consumer configures with the toolchain this build used, so it finds the same compiler
    # and, through vcpkg, the same OpenSSL and zlib (classic mode over this build's installed tree).
    set(_degitx_consumer_options
        -DDEGITX_TEST_PREFIX=${_degitx_install_prefix}
        -DCMAKE_PREFIX_PATH=${_degitx_install_prefix}
        -DVCPKG_MANIFEST_MODE=OFF)
    foreach(_var IN ITEMS CMAKE_BUILD_TYPE CMAKE_CXX_COMPILER CMAKE_TOOLCHAIN_FILE
                          CMAKE_OSX_DEPLOYMENT_TARGET VCPKG_TARGET_TRIPLET VCPKG_HOST_TRIPLET
                          VCPKG_INSTALLED_DIR VCPKG_CHAINLOAD_TOOLCHAIN_FILE)
        if(NOT "${${_var}}" STREQUAL "")
            list(APPEND _degitx_consumer_options "-D${_var}=${${_var}}")
        endif()
    endforeach()
    set(_degitx_consumer_dir "${PROJECT_BINARY_DIR}/install-test/consumer")
    add_test(NAME install.consumer
             COMMAND "${CMAKE_CTEST_COMMAND}"
                     --build-and-test "${CMAKE_CURRENT_SOURCE_DIR}/install" "${_degitx_consumer_dir}"
                     --build-generator "${CMAKE_GENERATOR}"
                     --build-project degitx_install_consumer
                     --build-makeprogram "${CMAKE_MAKE_PROGRAM}"
                     --build-config $<CONFIG>
                     --build-options ${_degitx_consumer_options}
                     --test-command degitx_install_consumer)
    # RUN_SERIAL: the nested build takes every core, which would skew timing tests run beside it.
    set_tests_properties(install.consumer PROPERTIES FIXTURES_REQUIRED degitx_installed
                                                     LABELS install RUN_SERIAL TRUE)
endif()
