#pragma once

// 64 x 64 -> 128-bit unsigned multiplication, shared by hashing and random number generation.
// Uses unsigned __int128 where the compiler has it, the _umul128 / __umulh intrinsics on MSVC,
// and portable 32-bit limb arithmetic during constant evaluation.

#include <degitx/core/compiler.hpp>

#include <cstdint>
#include <type_traits>

#if DEGITX_COMPILER_MSVC
#include <intrin.h> // _umul128, __umulh
#endif

namespace degitx::detail {

struct WideProduct {
    std::uint64_t low;
    std::uint64_t high;
};

DEGITX_FORCEINLINE constexpr WideProduct multiply_wide(std::uint64_t a, std::uint64_t b) noexcept {
#if defined(__SIZEOF_INT128__)
    __extension__ typedef unsigned __int128 U128; // NOLINT(modernize-use-using)
    const U128 product = static_cast<U128>(a) * b;
    return {.low = static_cast<std::uint64_t>(product),
            .high = static_cast<std::uint64_t>(product >> 64U)};
#else
    if (!std::is_constant_evaluated()) {
#if DEGITX_ARCH_X64
        std::uint64_t high = 0;
        const std::uint64_t low = _umul128(a, b, &high);
        return {.low = low, .high = high};
#else
        return {.low = a * b, .high = __umulh(a, b)};
#endif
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
    return {.low = low, .high = rh + (rm0 >> 32U) + (rm1 >> 32U) + carry};
#endif
}

} // namespace degitx::detail
