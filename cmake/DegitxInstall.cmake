# Install rules and the CMake package that find_package(degitx) loads (ADR 0019).

include_guard(GLOBAL)

include(GNUInstallDirs)
include(CMakePackageConfigHelpers)

# degitx_install_package()
#
# Called once, after every component is declared. With DEGITX_INSTALL on, installs:
#   <libdir>/libdegitx_<component>.a (degitx_<component>.lib)   every enabled component
#   <includedir>/degitx/...                                     their public headers + config.hpp
#   <libdir>/cmake/degitx/degitx-{config,config-version,targets*}.cmake
# The exported targets are degitx::<component> and degitx::common, the same names as in a build
# that embeds common with add_subdirectory.
function(degitx_install_package)
    if(NOT DEGITX_INSTALL)
        return()
    endif()

    get_property(components GLOBAL PROPERTY DEGITX_COMPONENTS)
    set(component_targets)
    foreach(component IN LISTS components)
        list(APPEND component_targets degitx_${component})
    endforeach()

    install(TARGETS ${component_targets}
        EXPORT degitx-targets
        ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}"
        FILE_SET HEADERS DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}")
    install(TARGETS degitx_common EXPORT degitx-targets)

    set(config_dir "${CMAKE_INSTALL_LIBDIR}/cmake/degitx")
    install(EXPORT degitx-targets
        NAMESPACE degitx::
        DESTINATION "${config_dir}")

    list(JOIN components ", " DEGITX_PACKAGE_COMPONENTS)
    string(APPEND DEGITX_PACKAGE_COMPONENTS ", common")
    configure_package_config_file(
        "${PROJECT_SOURCE_DIR}/cmake/degitx-config.cmake.in"
        "${PROJECT_BINARY_DIR}/degitx-config.cmake"
        INSTALL_DESTINATION "${config_dir}")
    # 0.x: a minor version may break the API (CHANGELOG.md), so only patch releases are
    # compatible. The file also rejects a package built for another pointer size.
    write_basic_package_version_file(
        "${PROJECT_BINARY_DIR}/degitx-config-version.cmake"
        VERSION "${degitx_common_VERSION}"
        COMPATIBILITY SameMinorVersion)
    install(FILES
        "${PROJECT_BINARY_DIR}/degitx-config.cmake"
        "${PROJECT_BINARY_DIR}/degitx-config-version.cmake"
        DESTINATION "${config_dir}")
endfunction()
