// UTF-8: validation, decoding and sanitizing agree with each other and with re-encoding, and
// Utf8Validator fed in pieces fails exactly where the text stops being a prefix of valid UTF-8.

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

    // The validator, fed in pieces of 1..8 bytes: valid as long as the bytes so far can still be
    // completed into valid text, that is up to the first error plus the maximal subpart there
    // when it is the cut start of a code point (lead C2..F4).
    std::size_t valid_until = text.size();
    if (first_error < text.size()) {
        const auto lead = static_cast<unsigned char>(text[first_error]);
        const bool cut_start = lead >= 0xC2 && lead <= 0xF4;
        valid_until =
            first_error + (cut_start ? degitx::utf8_decode(text.substr(first_error)).size : 0);
    }
    const std::size_t piece = size == 0 ? 1 : (data[0] % 8) + 1;
    degitx::Utf8Validator validator;
    for (std::size_t fed = 0; fed < text.size();) {
        const std::string_view next = text.substr(fed, piece);
        fed += next.size();
        const bool still_valid = validator.feed(next);
        DEGITX_CHECK(still_valid == validator.valid());
        DEGITX_CHECK(still_valid == (fed <= valid_until));
    }
    DEGITX_CHECK(validator.complete() == degitx::utf8_is_valid(text));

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
