if(NOT TARGET degitx_compress)
    return()
endif()

degitx_add_fuzz(inflate
    SOURCES inflate_fuzz.cpp
    DEPS degitx::compress
)
