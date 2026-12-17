#pragma once

// Private: the unsigned 128-bit sums of products that Poly1305 and X25519 accumulate on 64-bit
// CPUs. unsigned __int128 where the compiler has it (64-bit GCC and Clang); otherwise a pair
// of words over core's multiply_wide (64-bit MSVC: _umul128 / __umulh, with _addcarry_u64 for
// the sums on x64).
//
//   U128 product = mul(a, b);   sum = sum + product;   sum = sum + word;
//   widen(word)                 a word as a U128
//   lo(sum), hi(sum)            the low and the high 64 bits
//   shr(sum, n)                 the low 64 bits of sum >> n, for 0 < n < 64

#include <degitx/core/compiler.hpp>
#include <degitx/core/detail/int128.hpp>
#include <degitx/core/platform.hpp>

#include <cstdint>

#if DEGITX_COMPILER_MSVC && DEGITX_ARCH_X64
#include <intrin.h> // _addcarry_u64, __shiftright128
#endif

namespace degitx::crypto::detail {

#if defined(__SIZEOF_INT128__)

__extension__ typedef unsigned __int128 U128; // NOLINT(modernize-use-using): __extension__

DEGITX_FORCEINLINE U128 mul(std::uint64_t a, std::uint64_t b) noexcept {
    return static_cast<U128>(a) * b;
}
DEGITX_FORCEINLINE U128 widen(std::uint64_t x) noexcept {
    return x;
}
DEGITX_FORCEINLINE std::uint64_t lo(U128 x) noexcept {
    return static_cast<std::uint64_t>(x);
}
DEGITX_FORCEINLINE std::uint64_t hi(U128 x) noexcept {
    return static_cast<std::uint64_t>(x >> 64U);
}
DEGITX_FORCEINLINE std::uint64_t shr(U128 x, unsigned n) noexcept {
    return static_cast<std::uint64_t>(x >> n);
}

#else

struct U128 {
    std::uint64_t low;
    std::uint64_t high;
};

DEGITX_FORCEINLINE U128 mul(std::uint64_t a, std::uint64_t b) noexcept {
    const degitx::detail::WideProduct p = degitx::detail::multiply_wide(a, b);
    return {.low = p.low, .high = p.high};
}
DEGITX_FORCEINLINE U128 operator+(U128 a, U128 b) noexcept {
    U128 sum; // NOLINT(cppcoreguidelines-pro-type-member-init): both halves written below
#if DEGITX_COMPILER_MSVC && DEGITX_ARCH_X64
    const unsigned char carry = _addcarry_u64(0, a.low, b.low, &sum.low);
    static_cast<void>(_addcarry_u64(carry, a.high, b.high, &sum.high)); // no carry out of 128
#else
    sum.low = a.low + b.low;
    sum.high = a.high + b.high + (sum.low < a.low ? 1U : 0U);
#endif
    return sum;
}
DEGITX_FORCEINLINE U128 operator+(U128 a, std::uint64_t b) noexcept {
    return a + U128{.low = b, .high = 0};
}
DEGITX_FORCEINLINE U128 widen(std::uint64_t x) noexcept {
    return {.low = x, .high = 0};
}
DEGITX_FORCEINLINE std::uint64_t lo(U128 x) noexcept {
    return x.low;
}
DEGITX_FORCEINLINE std::uint64_t hi(U128 x) noexcept {
    return x.high;
}
DEGITX_FORCEINLINE std::uint64_t shr(U128 x, unsigned n) noexcept {
#if DEGITX_COMPILER_MSVC && DEGITX_ARCH_X64
    return __shiftright128(x.low, x.high, static_cast<unsigned char>(n));
#else
    return (x.low >> n) | (x.high << (64U - n));
#endif
}

#endif

} // namespace degitx::crypto::detail
