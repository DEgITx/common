#pragma once

// Shared helpers for the crypto tests. Expected values come from RFCs and FIPS examples, and
// otherwise from Python's hashlib/hmac (OpenSSL), computed independently of this library.

#include <degitx/core/encoding.hpp>

#include <cstddef>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace degitx::crypto::test {

inline std::span<const std::byte> bytes(std::string_view text) {
    return std::as_bytes(std::span{text.data(), text.size()});
}

inline std::string hex(std::span<const std::byte> data) {
    return hex_encode(data);
}

inline std::vector<std::byte> unhex(std::string_view text) {
    return hex_decode(text).value_or(std::vector<std::byte>{});
}

inline std::vector<std::byte> repeated(std::size_t count, unsigned char value) {
    return std::vector<std::byte>(count, std::byte{value});
}

// Every byte value, high bit included (librats' SHA-1 shifted promoted ints: UB from 0x80 up).
inline std::vector<std::byte> pattern(std::size_t size) {
    std::vector<std::byte> data(size);
    for (std::size_t i = 0; i < size; ++i) {
        data[i] = static_cast<std::byte>(((i * 167) + 13) & 0xffU);
    }
    return data;
}

} // namespace degitx::crypto::test
