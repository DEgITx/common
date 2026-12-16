#pragma once

// Private: the Merkle–Damgård framing shared by SHA-1, SHA-256 and SHA-512 (FIPS 180-4 §5.1):
// buffering input into blocks, and the final padding with the message length in bits.
// `compress(blocks, count)` processes `count` whole blocks at `blocks`.

#include <degitx/core/endian.hpp>
#include <degitx/crypto/memory.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>

namespace degitx::crypto::detail {

template <std::size_t BlockSize, class Compress>
inline void absorb(std::array<std::byte, BlockSize>& buffer, std::size_t& buffered,
                   std::uint64_t& length, std::span<const std::byte> data,
                   const Compress& compress) noexcept {
    // An empty span may carry a null pointer, which memcpy must not get even for zero bytes.
    if (data.empty()) {
        return;
    }
    length += data.size();
    const std::byte* input = data.data();
    std::size_t size = data.size();
    if (buffered != 0) {
        const std::size_t take = (std::min)(size, BlockSize - buffered);
        std::memcpy(buffer.data() + buffered, input, take);
        buffered += take;
        input += take;
        size -= take;
        if (buffered < BlockSize) {
            return;
        }
        compress(buffer.data(), 1);
        buffered = 0;
    }
    // Whole blocks straight from the input: no copy through the buffer.
    if (const std::size_t blocks = size / BlockSize; blocks != 0) {
        compress(input, blocks);
        input += blocks * BlockSize;
        size -= blocks * BlockSize;
    }
    if (size != 0) {
        std::memcpy(buffer.data(), input, size);
        buffered = size;
    }
}

// Appends 0x80, zeros and the big-endian bit length in the last LengthBytes (8 or 16) of the
// final block, compresses what is left and wipes the buffer.
template <std::size_t BlockSize, std::size_t LengthBytes, class Compress>
inline void pad_and_finish(std::array<std::byte, BlockSize>& buffer, std::size_t buffered,
                           std::uint64_t length, const Compress& compress) noexcept {
    static_assert(LengthBytes == 8 || LengthBytes == 16);
    buffer[buffered++] = std::byte{0x80};
    if (buffered > BlockSize - LengthBytes) {
        std::memset(buffer.data() + buffered, 0, BlockSize - buffered);
        compress(buffer.data(), 1);
        buffered = 0;
    }
    std::memset(buffer.data() + buffered, 0, BlockSize - 8 - buffered);
    if constexpr (LengthBytes == 16) {
        store_be<std::uint64_t>(buffer.data() + BlockSize - 16, length >> 61U);
    }
    store_be<std::uint64_t>(buffer.data() + BlockSize - 8, length << 3U);
    compress(buffer.data(), 1);
    secure_zero(buffer);
}

} // namespace degitx::crypto::detail
