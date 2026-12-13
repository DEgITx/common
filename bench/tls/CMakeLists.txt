if(NOT TARGET degitx_tls)
    return()
endif()

find_package(OpenSSL 3.0 REQUIRED)
degitx_add_bench(tls
    SOURCES
        tls_bench.cpp
        ${PROJECT_SOURCE_DIR}/tests/tls/certificates.cpp
)
# The benchmark certificates come from the test helper, made with OpenSSL directly.
target_include_directories(degitx_bench_tls PRIVATE "${PROJECT_SOURCE_DIR}/tests")
target_link_libraries(degitx_bench_tls PRIVATE OpenSSL::SSL OpenSSL::Crypto)
