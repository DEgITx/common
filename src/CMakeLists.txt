# Components, bottom-up. A component may only depend on components added before it
# (see docs/ARCHITECTURE.md §5).
add_subdirectory(degitx/core)
add_subdirectory(degitx/sys)
add_subdirectory(degitx/log)
add_subdirectory(degitx/json)
add_subdirectory(degitx/bencode)
add_subdirectory(degitx/metrics)
add_subdirectory(degitx/crypto)
add_subdirectory(degitx/async)
add_subdirectory(degitx/net)
add_subdirectory(degitx/tls)
add_subdirectory(degitx/url)
add_subdirectory(degitx/compress)
add_subdirectory(degitx/http)
add_subdirectory(degitx/ws)

get_property(_degitx_components GLOBAL PROPERTY DEGITX_COMPONENTS)

# DEGITX_SHARED (ADR 0020): one shared library with the objects of every component. Linking the
# object libraries PUBLIC puts their objects into this library and passes only their usage
# requirements (include directories, compile features, private link dependencies) on to the
# consumers of degitx::<component>.
if(DEGITX_SHARED)
    add_library(degitx_shared SHARED)
    set_target_properties(degitx_shared PROPERTIES OUTPUT_NAME degitx)
    foreach(_component IN LISTS _degitx_components)
        target_link_libraries(degitx_shared PUBLIC degitx_${_component})
    endforeach()
    degitx_target_options(degitx_shared LIBRARY)
endif()

# degitx::common links every enabled component.
add_library(degitx_common INTERFACE)
add_library(degitx::common ALIAS degitx_common)
set_target_properties(degitx_common PROPERTIES EXPORT_NAME common)
foreach(_component IN LISTS _degitx_components)
    target_link_libraries(degitx_common INTERFACE degitx::${_component})
endforeach()

degitx_install_package()
