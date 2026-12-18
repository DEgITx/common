degitx_add_fuzz(encoding
    SOURCES encoding_fuzz.cpp
    DEPS degitx::core
)
degitx_add_fuzz(parse
    SOURCES parse_fuzz.cpp
    DEPS degitx::core
)
degitx_add_fuzz(time
    SOURCES time_fuzz.cpp
    DEPS degitx::core
)
degitx_add_fuzz(utf8
    SOURCES utf8_fuzz.cpp
    DEPS degitx::core
)
degitx_add_fuzz(bit_set
    SOURCES bit_set_fuzz.cpp
    DEPS degitx::core
)
