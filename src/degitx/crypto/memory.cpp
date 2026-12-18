#include <degitx/core/endian.hpp>
#include <degitx/core/platform.hpp>
#include <degitx/crypto/memory.hpp>

#include <cstdint>
#include <cstring>

#if DEGITX_COMPILER_MSVC && DEGITX_ARCH_X86_FAMILY
#include <intrin.h> // __stosb
#endif

namespace degitx::crypto {
namespace {

// Makes `value` opaque to the optimizer: it cannot reason about what the value is afterwards,
// so it cannot, for example, stop a comparison loop once the difference is known to be nonzero.
template <class T>
inline T opaque(T value) noexcept {
#if DEGITX_COMPILER_GCC || DEGITX_COMPILER_CLANG
    __asm__("" : "+r"(value));
    return value;
#else
    // MSVC: volatile accesses are never removed or merged.
    volatile T copy = value;
    return copy;
#endif
}

} // namespace

void secure_zero(std::span<std::byte> data) noexcept {
    if (data.empty()) {
        return;
    }
#if DEGITX_COMPILER_GCC || DEGITX_COMPILER_CLANG
    std::memset(data.data(), 0, data.size());
    // The memory may be read by the assembly, as far as the compiler knows: the stores stay.
    __asm__ __volatile__("" : : "r"(data.data()) : "memory");
#elif DEGITX_ARCH_X86_FAMILY
    // MSVC on x86 and x64: one rep stosb, which the compiler never removes (Windows'
    // RtlSecureZeroMemory relies on that). Several times faster than the byte loop below for
    // the 32 to 300 bytes of a key schedule or a hash state.
    __stosb(reinterpret_cast<unsigned char*>(data.data()), 0, data.size());
#else
    volatile std::byte* bytes = data.data();
    for (std::size_t i = 0; i < data.size(); ++i) {
        bytes[i] = std::byte{0};
    }
#endif
}

bool constant_time_equal(std::span<const std::byte> a, std::span<const std::byte> b) noexcept {
    if (a.size() != b.size()) {
        return false;
    }
    const std::byte* left = a.data();
    const std::byte* right = b.data();
    std::size_t remaining = a.size();
    std::uint64_t difference = 0;
    for (; remaining >= 8; remaining -= 8, left += 8, right += 8) {
        difference =
            opaque(difference | (read_le<std::uint64_t>(left) ^ read_le<std::uint64_t>(right)));
    }
    for (; remaining > 0; --remaining, ++left, ++right) {
        difference = opaque(difference | std::to_integer<std::uint64_t>(*left ^ *right));
    }
    return difference == 0;
}

} // namespace degitx::crypto
