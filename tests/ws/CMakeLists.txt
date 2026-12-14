degitx_add_test(ws
    SOURCES
        connection_test.cpp
        frame_test.cpp
        handshake_test.cpp
        parser_test.cpp
)
if(TARGET degitx_tls)
    # wss: the connection over TLS, with the test certificates of the tls tests (made with OpenSSL).
    find_package(OpenSSL 3.0 REQUIRED)
    target_sources(degitx_test_ws PRIVATE connection_tls_test.cpp
                                          ../tls/certificates.cpp ../tls/certificates.hpp)
    target_link_libraries(degitx_test_ws PRIVATE degitx::tls OpenSSL::SSL OpenSSL::Crypto)
endif()
