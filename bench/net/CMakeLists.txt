degitx_add_bench(net
    SOURCES
        net_bench.cpp
)
if(DEGITX_SYSTEM STREQUAL "windows")
    target_link_libraries(degitx_bench_net PRIVATE ws2_32)
endif()
