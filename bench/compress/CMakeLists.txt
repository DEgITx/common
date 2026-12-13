if(NOT TARGET degitx_compress)
    return()
endif()

degitx_add_bench(compress
    SOURCES
        compress_bench.cpp
)
# zlib called directly is the baseline (imported targets are per directory).
find_package(ZLIB REQUIRED)
target_link_libraries(degitx_bench_compress PRIVATE ZLIB::ZLIB)
