degitx_add_bench(async
    SOURCES
        async_bench.cpp
        ${PROJECT_SOURCE_DIR}/tests/async/sockets.cpp
)
# The loopback socket helper is shared with the tests.
target_include_directories(degitx_bench_async PRIVATE "${PROJECT_SOURCE_DIR}/tests")
if(DEGITX_SYSTEM STREQUAL "windows")
    target_link_libraries(degitx_bench_async PRIVATE ws2_32)
endif()
