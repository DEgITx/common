#pragma once

// 64 x 64 -> 128-bit unsigned multiplication, shared by hashing and random number generation.
// Uses unsigned __int128 where the compiler has it (64-bit GCC and Clang), the _umul128 / __umulh
// intrinsics on 64-bit MSVC, and portable 32-bit limb arithmetic otherwise: during constant
// evaluation and on 32-bit targets, where each limb product is one 32 x 32 -> 64 multiply.

#include <degitx/core/compiler.hpp>
#include <degitx/core/platform.hpp>

#include <cstdint>
#include <type_traits>

#if DEGITX_COMPILER_MSVC
#include <intrin.h> // _umul128, __umulh, __emulu
#endif

namespace degitx::detail {

struct WideProduct {
    std::uint64_t low;
    std::uint64_t high;
};

// One 32 x 32 -> 64 multiply. MSVC on x86 calls its 64 x 64 helper (_allmul) for a plain
// product of two std::uint64_t, even when both are zero-extended; __emulu is one `mul`.
DEGITX_FORCEINLINE constexpr std::uint64_t multiply_32x32(std::uint32_t a,
                                                          std::uint32_t b) noexcept {
#if DEGITX_COMPILER_MSVC && DEGITX_ARCH_X86_32
    if (!std::is_constant_evaluated()) {
        return __emulu(a, b);
    }
#endif
    return static_cast<std::uint64_t>(a) * b;
}

DEGITX_FORCEINLINE constexpr WideProduct multiply_wide_portable(std::uint64_t a,
                                                                std::uint64_t b) noexcept {
    const auto ha = static_cast<std::uint32_t>(a >> 32U);
    const auto hb = static_cast<std::uint32_t>(b >> 32U);
    const auto la = static_cast<std::uint32_t>(a);
    const auto lb = static_cast<std::uint32_t>(b);
    const std::uint64_t rh = multiply_32x32(ha, hb);
    const std::uint64_t rm0 = multiply_32x32(ha, lb);
    const std::uint64_t rm1 = multiply_32x32(hb, la);
    const std::uint64_t rl = multiply_32x32(la, lb);
    const std::uint64_t t = rl + (rm0 << 32U);
    std::uint64_t carry = t < rl ? 1U : 0U;
    const std::uint64_t low = t + (rm1 << 32U);
    carry += low < t ? 1U : 0U;
    return {.low = low, .high = rh + (rm0 >> 32U) + (rm1 >> 32U) + carry};
}

DEGITX_FORCEINLINE constexpr WideProduct multiply_wide(std::uint64_t a, std::uint64_t b) noexcept {
#if defined(__SIZEOF_INT128__)
    __extension__ typedef unsigned __int128 U128; // NOLINT(modernize-use-using)
    const U128 product = static_cast<U128>(a) * b;
    return {.low = static_cast<std::uint64_t>(product),
            .high = static_cast<std::uint64_t>(product >> 64U)};
#elif DEGITX_COMPILER_MSVC && DEGITX_ARCH_64BIT
    if (!std::is_constant_evaluated()) {
#if DEGITX_ARCH_X64
        std::uint64_t high = 0;
        const std::uint64_t low = _umul128(a, b, &high);
        return {.low = low, .high = high};
#else
        return {.low = a * b, .high = __umulh(a, b)};
#endif
    }
    return multiply_wide_portable(a, b);
#else
    return multiply_wide_portable(a, b);
#endif
}

} // namespace degitx::detail
