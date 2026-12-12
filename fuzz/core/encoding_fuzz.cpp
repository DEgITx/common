// Hex and base64 decoders: no crash on any input; accepted text is the canonical encoding of
// what it decodes to (padding aside); encode -> decode round-trips.

#include <degitx/core/assert.hpp>
#include <degitx/core/encoding.hpp>

#include <fuzz_target.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace {

std::string_view without_padding(std::string_view text) {
    while (!text.empty() && text.back() == '=') {
        text.remove_suffix(1);
    }
    return text;
}

bool same_bytes(const std::vector<std::byte>& bytes, std::span<const std::byte> expected) {
    return std::equal(bytes.begin(), bytes.end(), expected.begin(), expected.end());
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    const std::string_view text(reinterpret_cast<const char*>(data), size);
    const auto bytes = std::as_bytes(std::span(data, size));

    if (const auto decoded = degitx::base64_decode(text)) {
        DEGITX_CHECK(without_padding(degitx::base64_encode(*decoded)) == without_padding(text));
    }
    if (const auto decoded = degitx::base64url_decode(text)) {
        DEGITX_CHECK(degitx::base64url_encode(*decoded) == without_padding(text));
    }
    if (const auto decoded = degitx::hex_decode(text)) {
        DEGITX_CHECK(degitx::hex_decode(degitx::hex_encode(*decoded)).has_value());
        DEGITX_CHECK(text.size() == decoded->size() * 2);
    }

    const auto base64 = degitx::base64_decode(degitx::base64_encode(bytes));
    DEGITX_CHECK(base64.has_value() && same_bytes(*base64, bytes));
    const auto base64url = degitx::base64url_decode(degitx::base64url_encode(bytes));
    DEGITX_CHECK(base64url.has_value() && same_bytes(*base64url, bytes));
    const auto hex = degitx::hex_decode(degitx::hex_encode(bytes, degitx::HexCase::upper));
    DEGITX_CHECK(hex.has_value() && same_bytes(*hex, bytes));
    return 0;
}
