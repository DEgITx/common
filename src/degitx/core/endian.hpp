#pragma once

// Byte order: byteswap (C++23 std::byteswap) and unaligned little/big-endian loads and stores.
//
// load_le / load_be / store_le / store_be work on any address (no alignment requirement) and
// compile to a single (possibly byte-swapping) move. They do not check bounds; use ByteReader /
// ByteWriter (byte_io.hpp) for parsing untrusted input.

#include <degitx/core/platform.hpp>

#include <bit>
#include <concepts>
#include <cstdint>
#include <cstring>
#include <type_traits>

#if DEGITX_COMPILER_MSVC
#include <stdlib.h> // _byteswap_*
#endif

namespace degitx {

// Integer types with a byte representation: every integral type except bool.
template <class T>
concept ByteOrderInteger = std::integral<T> && !std::same_as<std::remove_cv_t<T>, bool>;

// Reverses the bytes of `value`.
template <ByteOrderInteger T>
[[nodiscard]] constexpr T byteswap(T value) noexcept {
    if constexpr (sizeof(T) == 1) {
        return value;
    } else {
        using U = std::make_unsigned_t<T>;
        const auto u = static_cast<U>(value);
        if (std::is_constant_evaluated()) {
            std::uint64_t source = u;
            std::uint64_t result = 0;
            for (std::size_t i = 0; i < sizeof(T); ++i) {
                result = (result << 8U) | (source & 0xFFU);
                source >>= 8U;
            }
            return static_cast<T>(static_cast<U>(result));
        }
#if DEGITX_COMPILER_MSVC
        if constexpr (sizeof(T) == 2) {
            return static_cast<T>(_byteswap_ushort(u));
        } else if constexpr (sizeof(T) == 4) {
            return static_cast<T>(_byteswap_ulong(u));
        } else {
            static_assert(sizeof(T) == 8);
            return static_cast<T>(_byteswap_uint64(u));
        }
#else
        if constexpr (sizeof(T) == 2) {
            return static_cast<T>(__builtin_bswap16(u));
        } else if constexpr (sizeof(T) == 4) {
            return static_cast<T>(__builtin_bswap32(u));
        } else {
            static_assert(sizeof(T) == 8);
            return static_cast<T>(__builtin_bswap64(u));
        }
#endif
    }
}

// Conversions between native order and a fixed order. All supported targets are little-endian
// (platform.hpp), so the LE variants are identities; they exist to make intent explicit.
template <ByteOrderInteger T>
[[nodiscard]] constexpr T to_le(T value) noexcept {
    return value;
}
template <ByteOrderInteger T>
[[nodiscard]] constexpr T from_le(T value) noexcept {
    return value;
}
template <ByteOrderInteger T>
[[nodiscard]] constexpr T to_be(T value) noexcept {
    return byteswap(value);
}
template <ByteOrderInteger T>
[[nodiscard]] constexpr T from_be(T value) noexcept {
    return byteswap(value);
}

// Reads sizeof(T) bytes at `source` (any alignment).
template <ByteOrderInteger T>
[[nodiscard]] inline T load_le(const void* source) noexcept {
    T value{};
    std::memcpy(&value, source, sizeof(T));
    return from_le(value);
}
template <ByteOrderInteger T>
[[nodiscard]] inline T load_be(const void* source) noexcept {
    T value{};
    std::memcpy(&value, source, sizeof(T));
    return from_be(value);
}

// Writes sizeof(T) bytes at `target` (any alignment).
template <ByteOrderInteger T>
inline void store_le(void* target, T value) noexcept {
    const T ordered = to_le(value);
    std::memcpy(target, &ordered, sizeof(T));
}
template <ByteOrderInteger T>
inline void store_be(void* target, T value) noexcept {
    const T ordered = to_be(value);
    std::memcpy(target, &ordered, sizeof(T));
}

} // namespace degitx
