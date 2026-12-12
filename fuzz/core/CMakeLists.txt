# Plumbing check for the fuzzing setup; replaced by real core targets (utf8, base64, time)
# in stage 1.
degitx_add_fuzz(smoke
    SOURCES smoke_fuzz.cpp
    DEPS degitx::core
)
