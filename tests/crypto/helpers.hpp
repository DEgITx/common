#pragma once

// Shared helpers for the crypto tests. Expected values come from RFCs, FIPS examples and Project
// Wycheproof, and otherwise from Python's hashlib/hmac and pyca/cryptography (OpenSSL), computed
// independently of this library.

#include <degitx/core/encoding.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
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

// A fixed-size key, nonce or tag from hex; the text must have exactly 2 * N digits.
template <std::size_t N>
std::array<std::byte, N> unhex_array(std::string_view text) {
    std::array<std::byte, N> out{};
    const std::vector<std::byte> bytes = unhex(text);
    EXPECT_EQ(bytes.size(), N) << text;
    std::copy_n(bytes.begin(), (std::min)(bytes.size(), N), out.begin());
    return out;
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
