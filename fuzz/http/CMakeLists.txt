degitx_add_fuzz(http_request
    SOURCES request_fuzz.cpp transcript.hpp
    DEPS degitx::http
)
degitx_add_fuzz(http_response
    SOURCES response_fuzz.cpp transcript.hpp
    DEPS degitx::http
)
degitx_add_fuzz(http_chunked
    SOURCES chunked_fuzz.cpp transcript.hpp
    DEPS degitx::http
)
