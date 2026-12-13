if(NOT TARGET degitx_tls)
    return()
endif()

degitx_add_test(tls
    SOURCES
        certificates.cpp
        certificates.hpp
        stream_test.cpp
        trust_store_test.cpp
)
# The test certificates are made with OpenSSL directly (imported targets are per directory).
find_package(OpenSSL 3.0 REQUIRED)
target_link_libraries(degitx_test_tls PRIVATE OpenSSL::SSL OpenSSL::Crypto)
