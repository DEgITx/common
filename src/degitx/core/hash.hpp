#pragma once

// Non-cryptographic hashing (ADR 0002).
//
//   hash_bytes(data, seed)   64-bit hash of a byte sequence (std::string_view or a byte span):
//                            rapidhash V3. Usable in constant expressions for string_view.
//   hash_mix(x)              bijective 64-bit integer mixer (splitmix64 finalizer).
//   hash_combine(seed, h)    order-dependent combination of two hashes.
//   Hash<T>                  hasher for std::unordered_* and our containers: integers, enums,
//                            pointers, floating point, std::string / std::string_view
//                            (transparent). Specialize it for your own types.
//   TransparentHash          transparent hasher for string keys:
//                            std::unordered_map<std::string, V, TransparentHash, std::equal_to<>>
//                            then supports find(std::string_view) without a temporary string.
//
// Values are stable across platforms and builds for a given library version, but are not a
// persistence format: they may change between versions (CHANGELOG notes it). Not resistant to
// deliberate collision attacks (HashDoS) unless a secret seed is used; never use it for
// security purposes.
//
// detail::rapidhash is ported from rapidhash V3 (https://github.com/Nicoshev/rapidhash), based on
// wyhash by Wang Yi; its output is bit-identical to rapidhash() / rapidhash_withSeed()
// (RAPIDHASH_COMPACT, RAPIDHASH_FAST). Original license:
//
//   Copyright (C) 2025 Nicolas De Carli
//
//   Permission is hereby granted, free of charge, to any person obtaining a copy of this
//   software and associated documentation files (the "Software"), to deal in the Software
//   without restriction, including without limitation the rights to use, copy, modify, merge,
//   publish, distribute, sublicense, and/or sell copies of the Software, and to permit persons
//   to whom the Software is furnished to do so, subject to the following conditions:
//
//   The above copyright notice and this permission notice shall be included in all copies or
//   substantial portions of the Software.
//
//   THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED,
//   INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR
//   PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE
//   FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR
//   OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
//   DEALINGS IN THE SOFTWARE.

#include <degitx/core/compiler.hpp>
#include <degitx/core/endian.hpp>

#include <array>
#include <bit>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>

#if DEGITX_COMPILER_MSVC
#include <intrin.h> // _umul128, __umulh
#endif

namespace degitx {
namespace detail::rapidhash {

inline constexpr std::array<std::uint64_t, 8> kSecret = {
    0x2d358dccaa6c78a5ULL, 0x8bb84b93962eacc9ULL, 0x4b33a62ed433d4a3ULL, 0x4d5a2da51de1aa47ULL,
    0xa0761d6478bd642fULL, 0xe7037ed1a0b428dbULL, 0x90ed1765281c388cULL, 0xaaaaaaaaaaaaaaaaULL,
};

// 64x64 -> 128-bit multiply: a = low half, b = high half.
DEGITX_FORCEINLINE constexpr void mum(std::uint64_t& a, std::uint64_t& b) noexcept {
#if defined(__SIZEOF_INT128__)
    __extension__ typedef unsigned __int128 U128; // NOLINT(modernize-use-using)
    const U128 product = static_cast<U128>(a) * b;
    a = static_cast<std::uint64_t>(product);
    b = static_cast<std::uint64_t>(product >> 64U);
#else
    if (!std::is_constant_evaluated()) {
#if DEGITX_ARCH_X64
        a = _umul128(a, b, &b);
#else
        const std::uint64_t high = __umulh(a, b);
        a *= b;
        b = high;
#endif
        return;
    }
    const std::uint64_t ha = a >> 32U;
    const std::uint64_t hb = b >> 32U;
    const std::uint64_t la = a & 0xFFFFFFFFU;
    const std::uint64_t lb = b & 0xFFFFFFFFU;
    const std::uint64_t rh = ha * hb;
    const std::uint64_t rm0 = ha * lb;
    const std::uint64_t rm1 = hb * la;
    const std::uint64_t rl = la * lb;
    const std::uint64_t t = rl + (rm0 << 32U);
    std::uint64_t carry = t < rl ? 1U : 0U;
    const std::uint64_t low = t + (rm1 << 32U);
    carry += low < t ? 1U : 0U;
    a = low;
    b = rh + (rm0 >> 32U) + (rm1 >> 32U) + carry;
#endif
}

DEGITX_FORCEINLINE constexpr std::uint64_t mix(std::uint64_t a, std::uint64_t b) noexcept {
    mum(a, b);
    return a ^ b;
}

DEGITX_FORCEINLINE constexpr std::uint64_t read64(const char* p) noexcept {
    if (std::is_constant_evaluated()) {
        std::uint64_t value = 0;
        for (unsigned i = 0; i < 8; ++i) {
            value |= std::uint64_t{static_cast<unsigned char>(p[i])} << (8U * i);
        }
        return value;
    }
    return load_le<std::uint64_t>(p);
}

DEGITX_FORCEINLINE constexpr std::uint64_t read32(const char* p) noexcept {
    if (std::is_constant_evaluated()) {
        std::uint64_t value = 0;
        for (unsigned i = 0; i < 4; ++i) {
            value |= std::uint64_t{static_cast<unsigned char>(p[i])} << (8U * i);
        }
        return value;
    }
    return load_le<std::uint32_t>(p);
}

DEGITX_FORCEINLINE constexpr std::uint64_t finish(std::uint64_t a, std::uint64_t b,
                                                  std::uint64_t seed, std::size_t len) noexcept {
    a ^= kSecret[1];
    b ^= seed;
    mum(a, b);
    return mix(a ^ kSecret[7], b ^ kSecret[1] ^ len);
}

// Inputs longer than 16 bytes. Kept out of line: the short path below stays small enough to
// inline into hash-table lookups, and the call is noise next to the work for long inputs.
DEGITX_NOINLINE constexpr std::uint64_t hash_long(const char* p, std::size_t len,
                                                  std::uint64_t seed) noexcept {
    const auto& s = kSecret;
    std::size_t i = len;
    if (len > 112) {
        std::uint64_t see1 = seed;
        std::uint64_t see2 = seed;
        std::uint64_t see3 = seed;
        std::uint64_t see4 = seed;
        std::uint64_t see5 = seed;
        std::uint64_t see6 = seed;
        do {
            seed = mix(read64(p) ^ s[0], read64(p + 8) ^ seed);
            see1 = mix(read64(p + 16) ^ s[1], read64(p + 24) ^ see1);
            see2 = mix(read64(p + 32) ^ s[2], read64(p + 40) ^ see2);
            see3 = mix(read64(p + 48) ^ s[3], read64(p + 56) ^ see3);
            see4 = mix(read64(p + 64) ^ s[4], read64(p + 72) ^ see4);
            see5 = mix(read64(p + 80) ^ s[5], read64(p + 88) ^ see5);
            see6 = mix(read64(p + 96) ^ s[6], read64(p + 104) ^ see6);
            p += 112;
            i -= 112;
        } while (i > 112);
        seed ^= see1;
        see2 ^= see3;
        see4 ^= see5;
        seed ^= see6;
        see2 ^= see4;
        seed ^= see2;
    }
    if (i > 16) {
        seed = mix(read64(p) ^ s[2], read64(p + 8) ^ seed);
        if (i > 32) {
            seed = mix(read64(p + 16) ^ s[2], read64(p + 24) ^ seed);
            if (i > 48) {
                seed = mix(read64(p + 32) ^ s[1], read64(p + 40) ^ seed);
                if (i > 64) {
                    seed = mix(read64(p + 48) ^ s[1], read64(p + 56) ^ seed);
                    if (i > 80) {
                        seed = mix(read64(p + 64) ^ s[2], read64(p + 72) ^ seed);
                        if (i > 96) {
                            seed = mix(read64(p + 80) ^ s[1], read64(p + 88) ^ seed);
                        }
                    }
                }
            }
        }
    }
    return finish(read64(p + i - 16) ^ i, read64(p + i - 8), seed, i);
}

DEGITX_FORCEINLINE constexpr std::uint64_t hash(const char* p, std::size_t len,
                                                std::uint64_t seed) noexcept {
    seed ^= mix(seed ^ kSecret[2], kSecret[1]);
    if (len > 16) [[unlikely]] {
        return hash_long(p, len, seed);
    }
    std::uint64_t a = 0;
    std::uint64_t b = 0;
    if (len >= 4) {
        seed ^= len;
        if (len >= 8) {
            a = read64(p);
            b = read64(p + len - 8);
        } else {
            a = read32(p);
            b = read32(p + len - 4);
        }
    } else if (len > 0) {
        a = (std::uint64_t{static_cast<unsigned char>(p[0])} << 45U) |
            static_cast<unsigned char>(p[len - 1]);
        b = static_cast<unsigned char>(p[len >> 1U]);
    }
    return finish(a, b, seed, len);
}

} // namespace detail::rapidhash

// --- Byte sequences --------------------------------------------------------------------------

[[nodiscard]] constexpr std::uint64_t hash_bytes(std::string_view data,
                                                 std::uint64_t seed = 0) noexcept {
    return detail::rapidhash::hash(data.data(), data.size(), seed);
}

[[nodiscard]] inline std::uint64_t hash_bytes(std::span<const std::byte> data,
                                              std::uint64_t seed = 0) noexcept {
    return detail::rapidhash::hash(reinterpret_cast<const char*>(data.data()), data.size(), seed);
}

// (pointer, length) is deliberately not a call form: it would silently bind as
// (std::string_view{pointer}, seed). Pass std::string_view{pointer, length} or a span.
template <class Pointer, class Integer>
    requires std::is_pointer_v<Pointer> && std::integral<Integer>
std::uint64_t hash_bytes(Pointer, Integer) = delete;

// --- Integers and combination ----------------------------------------------------------------

// Bijective: distinct inputs never collide. Spreads consecutive keys over all bits, unlike the
// identity std::hash of most standard libraries.
[[nodiscard]] constexpr std::uint64_t hash_mix(std::uint64_t value) noexcept {
    value ^= value >> 30U;
    value *= 0xbf58476d1ce4e5b9ULL;
    value ^= value >> 27U;
    value *= 0x94d049bb133111ebULL;
    value ^= value >> 31U;
    return value;
}

// Combines `seed` (the hash so far) with the next hash `value`. Order matters.
[[nodiscard]] constexpr std::uint64_t hash_combine(std::uint64_t seed,
                                                   std::uint64_t value) noexcept {
    return detail::rapidhash::mix(seed ^ detail::rapidhash::kSecret[0],
                                  value ^ detail::rapidhash::kSecret[1]);
}

// --- Hash<T> ---------------------------------------------------------------------------------

// Customization point. A specialization must be a pure function of the value: equal values give
// equal hashes in every process.
template <class T>
struct Hash;

template <class T>
    requires std::integral<T> || std::is_enum_v<T>
struct Hash<T> {
    [[nodiscard]] constexpr std::size_t operator()(T value) const noexcept {
        if constexpr (std::is_enum_v<T>) {
            return Hash<std::underlying_type_t<T>>{}(static_cast<std::underlying_type_t<T>>(value));
        } else {
            return static_cast<std::size_t>(
                hash_mix(static_cast<std::uint64_t>(static_cast<std::make_unsigned_t<T>>(value))));
        }
    }
};

template <class T>
    requires std::floating_point<T>
struct Hash<T> {
    [[nodiscard]] std::size_t operator()(T value) const noexcept {
        // +0.0 == -0.0, so they must hash equally. NaN != NaN, so any hash will do.
        const T normalized = value == T{0} ? T{0} : value;
        if constexpr (sizeof(T) == 4) {
            return static_cast<std::size_t>(hash_mix(std::bit_cast<std::uint32_t>(normalized)));
        } else if constexpr (sizeof(T) == 8) {
            return static_cast<std::size_t>(hash_mix(std::bit_cast<std::uint64_t>(normalized)));
        } else {
            // long double: hash the value as double (equal values stay equal).
            return Hash<double>{}(static_cast<double>(normalized));
        }
    }
};

template <class T>
struct Hash<T*> {
    [[nodiscard]] std::size_t operator()(T* pointer) const noexcept {
        return static_cast<std::size_t>(hash_mix(reinterpret_cast<std::uintptr_t>(pointer)));
    }
};

// Strings hash their content; std::string and std::string_view of equal text hash equally.
template <>
struct Hash<std::string_view> {
    using is_transparent = void;
    [[nodiscard]] constexpr std::size_t operator()(std::string_view text) const noexcept {
        return static_cast<std::size_t>(hash_bytes(text));
    }
};

template <class Traits, class Allocator>
struct Hash<std::basic_string<char, Traits, Allocator>> : Hash<std::string_view> {};

// Transparent hasher for string-keyed unordered containers (std::string, std::pmr::string,
// std::string_view and string literals all hash equally).
struct TransparentHash : Hash<std::string_view> {};

} // namespace degitx
