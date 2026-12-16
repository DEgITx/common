# Components, bottom-up. A component may only depend on components added before it
# (see docs/ARCHITECTURE.md §5).
add_subdirectory(degitx/core)
add_subdirectory(degitx/sys)
add_subdirectory(degitx/log)
add_subdirectory(degitx/json)
add_subdirectory(degitx/metrics)
add_subdirectory(degitx/crypto)
add_subdirectory(degitx/async)
add_subdirectory(degitx/net)
add_subdirectory(degitx/tls)
add_subdirectory(degitx/url)
add_subdirectory(degitx/compress)
add_subdirectory(degitx/http)
add_subdirectory(degitx/ws)

# degitx::common links every enabled component.
get_property(_degitx_components GLOBAL PROPERTY DEGITX_COMPONENTS)
add_library(degitx_common INTERFACE)
add_library(degitx::common ALIAS degitx_common)
set_target_properties(degitx_common PROPERTIES EXPORT_NAME common)
foreach(_component IN LISTS _degitx_components)
    target_link_libraries(degitx_common INTERFACE degitx::${_component})
endforeach()

degitx_install_package()
