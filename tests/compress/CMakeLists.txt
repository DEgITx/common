if(NOT TARGET degitx_compress)
    return()
endif()

degitx_add_test(compress
    SOURCES
        compress_test.cpp
)
