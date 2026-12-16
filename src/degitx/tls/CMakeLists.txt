# Optional: built only with OpenSSL (DEGITX_WITH_OPENSSL; vcpkg feature "tls").
if(NOT DEGITX_WITH_OPENSSL)
    return()
endif()

find_package(OpenSSL 3.0 REQUIRED)

degitx_add_component(tls
    SOURCES
        context.cpp
        context.hpp
        detail/engine.hpp
        engine.cpp
        platform/system_roots.hpp
        stream.hpp
        tls.hpp
        trust_store.cpp
        trust_store.hpp
    WINDOWS_SOURCES
        platform/system_roots_windows.cpp
    LINUX_SOURCES
        platform/system_roots_linux.cpp
    APPLE_SOURCES
        platform/system_roots_apple.cpp
    PRIVATE_HEADERS
        detail/openssl.hpp
    PUBLIC_DEPS
        degitx::core
        degitx::sys
        degitx::async
        degitx::net
)
target_link_libraries(degitx_tls PRIVATE OpenSSL::SSL OpenSSL::Crypto)
if(TARGET degitx_tls_header_check)
    # detail/openssl.hpp is private but checked like the rest: it needs OpenSSL's headers.
    target_link_libraries(degitx_tls_header_check PRIVATE OpenSSL::SSL)
endif()
if(DEGITX_SYSTEM STREQUAL "windows")
    target_link_libraries(degitx_tls PRIVATE crypt32)
elseif(DEGITX_SYSTEM STREQUAL "macos" OR DEGITX_SYSTEM STREQUAL "ios")
    target_link_libraries(degitx_tls PRIVATE "-framework Security" "-framework CoreFoundation")
endif()
