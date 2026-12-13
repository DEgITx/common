# Optional: built only with zlib (DEGITX_WITH_ZLIB; vcpkg feature "zlib").
if(NOT DEGITX_WITH_ZLIB)
    return()
endif()

find_package(ZLIB REQUIRED)

degitx_add_component(compress
    SOURCES
        compress.cpp
        compress.hpp
    PUBLIC_DEPS
        degitx::core
)
target_link_libraries(degitx_compress PRIVATE ZLIB::ZLIB)
