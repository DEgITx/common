degitx_add_bench(crypto
    SOURCES
        crypto_bench.cpp
)
if(DEGITX_SYSTEM STREQUAL "windows")
    target_link_libraries(degitx_bench_crypto PRIVATE bcrypt)
endif()
