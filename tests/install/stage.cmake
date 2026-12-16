# cmake -DBUILD_DIR=<build> -DPREFIX=<dir> -DCONFIG=<config> -P stage.cmake
#
# Installs the package into a fresh PREFIX for the install.consumer test. The prefix is wiped
# first, so a header the build no longer installs cannot linger from an earlier run.
file(REMOVE_RECURSE "${PREFIX}")
execute_process(
    COMMAND "${CMAKE_COMMAND}" --install "${BUILD_DIR}" --prefix "${PREFIX}" --config "${CONFIG}"
    COMMAND_ERROR_IS_FATAL ANY)
