degitx_add_fuzz(hash
    SOURCES hash_fuzz.cpp
    DEPS degitx::crypto
)

degitx_add_fuzz(cipher
    SOURCES cipher_fuzz.cpp
    DEPS degitx::crypto
)
