degitx_add_component(http
    SOURCES
        client.cpp
        client.hpp
        detail/syntax.hpp
        headers.cpp
        headers.hpp
        message.cpp
        message.hpp
        parser.cpp
        parser.hpp
        server.cpp
        server.hpp
        upgraded.hpp
    PUBLIC_DEPS
        degitx::core
        degitx::async
        degitx::net
        degitx::url
)

# Optional: https for the client (its options hold a tls::Context, hence public), and
# decompression of response bodies.
# By target name, as degitx_add_component() does (degitx::<name> is the shared library in a
# DEGITX_SHARED build).
if(TARGET degitx_tls)
    target_link_libraries(degitx_http PUBLIC degitx_tls)
endif()
if(TARGET degitx_compress)
    target_link_libraries(degitx_http PRIVATE degitx_compress)
endif()
