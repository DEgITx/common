degitx_add_test(http
    SOURCES
        client_test.cpp
        headers_test.cpp
        message_test.cpp
        parse_driver.hpp
        parser_test.cpp
        raw_client.hpp
        server_test.cpp
)
if(TARGET degitx_tls)
    # The client and server over TLS, with the test certificates of the tls tests (made with OpenSSL).
    find_package(OpenSSL 3.0 REQUIRED)
    target_sources(degitx_test_http PRIVATE client_tls_test.cpp server_tls_test.cpp
                                            ../tls/certificates.cpp ../tls/certificates.hpp)
    target_link_libraries(degitx_test_http PRIVATE degitx::tls OpenSSL::SSL OpenSSL::Crypto)
endif()
if(TARGET degitx_compress)
    # Compressed responses for the client tests.
    target_link_libraries(degitx_test_http PRIVATE degitx::compress)
endif()
