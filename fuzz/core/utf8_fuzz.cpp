// UTF-8: validation, decoding and sanitizing agree with each other and with re-encoding.

#include <degitx/core/assert.hpp>
#include <degitx/core/utf8.hpp>

#include <fuzz_target.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    const std::string_view text(reinterpret_cast<const char*>(data), size);

    // A decoding loop covers the input; it is error-free exactly when the text is valid, and
    // every decoded code point re-encodes to the bytes it came from.
    std::size_t position = 0;
    std::size_t first_error = text.size();
    std::array<char, degitx::kUtf8MaxSequenceSize> buffer{};
    while (position < text.size()) {
        const degitx::Utf8Decoded decoded = degitx::utf8_decode(text.substr(position));
        DEGITX_CHECK(decoded.size >= 1 && decoded.size <= degitx::kUtf8MaxSequenceSize);
        DEGITX_CHECK(position + decoded.size <= text.size());
        if (decoded.valid) {
            const std::size_t encoded = degitx::utf8_encode(decoded.code_point, buffer);
            DEGITX_CHECK(encoded == decoded.size);
            DEGITX_CHECK(std::string_view(buffer.data(), encoded) ==
                         text.substr(position, decoded.size));
        } else if (first_error == text.size()) {
            first_error = position;
        }
        position += decoded.size;
    }
    DEGITX_CHECK(degitx::utf8_valid_prefix(text) == first_error);
    DEGITX_CHECK(degitx::utf8_is_valid(text) == (first_error == text.size()));

    const std::string sanitized = degitx::utf8_sanitize(text);
    DEGITX_CHECK(degitx::utf8_is_valid(sanitized));
    DEGITX_CHECK(degitx::utf8_is_valid(text) == (sanitized == text));

    // Truncating valid text keeps it valid and drops at most three bytes beyond the limit.
    const std::size_t limit = size == 0 ? 0 : data[0] % (size + 1);
    const std::string_view cut = degitx::utf8_truncate(sanitized, limit);
    DEGITX_CHECK(cut.size() <= limit && cut.size() + 3 >= std::min(limit, sanitized.size()));
    DEGITX_CHECK(degitx::utf8_is_valid(cut));
    return 0;
}
