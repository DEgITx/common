#include <degitx/core/crc.hpp>
#include <degitx/core/endian.hpp>
#include <degitx/core/platform.hpp>
#include <degitx/core/platform/cpu_features.hpp>

#include <array>

#if DEGITX_ARCH_X86_FAMILY
#include <nmmintrin.h> // _mm_crc32_*
#elif DEGITX_ARCH_ARM64 && !DEGITX_COMPILER_MSVC
#include <arm_acle.h> // __crc32*
#endif

// Target attributes let one binary carry the instruction-set specific functions; they are only
// called after run-time detection. MSVC needs no attribute for intrinsics.
#if DEGITX_ARCH_X86_FAMILY && (DEGITX_COMPILER_CLANG || DEGITX_COMPILER_GCC)
#define DEGITX_TARGET_SSE42 __attribute__((target("sse4.2")))
#else
#define DEGITX_TARGET_SSE42
#endif

#if DEGITX_ARCH_ARM64 && defined(__ARM_FEATURE_CRC32)
#define DEGITX_TARGET_ARM_CRC
#elif DEGITX_ARCH_ARM64 && DEGITX_COMPILER_CLANG
#define DEGITX_TARGET_ARM_CRC __attribute__((target("crc")))
#elif DEGITX_ARCH_ARM64 && DEGITX_COMPILER_GCC
#define DEGITX_TARGET_ARM_CRC __attribute__((target("+crc")))
#endif

// Windows on arm64 (MSVC) and 32-bit arm (ARMv7 has no CRC instructions) use the portable path.
#define DEGITX_HAS_ARM_CRC (DEGITX_ARCH_ARM64 && !DEGITX_COMPILER_MSVC)

namespace degitx {
namespace {

using Tables = std::array<std::array<std::uint32_t, 256>, 8>;

// Slicing-by-8 tables for a reflected polynomial: t[0] is the classic byte table, t[k][i] is the
// CRC of byte i followed by k zero bytes.
consteval Tables make_tables(std::uint32_t polynomial) {
    Tables tables{};
    for (std::uint32_t i = 0; i < 256; ++i) {
        std::uint32_t crc = i;
        for (int bit = 0; bit < 8; ++bit) {
            crc = (crc & 1U) != 0 ? (crc >> 1U) ^ polynomial : crc >> 1U;
        }
        tables[0][i] = crc;
    }
    for (std::size_t k = 1; k < 8; ++k) {
        for (std::size_t i = 0; i < 256; ++i) {
            const std::uint32_t previous = tables[k - 1][i];
            tables[k][i] = (previous >> 8U) ^ tables[0][previous & 0xFFU];
        }
    }
    return tables;
}

constexpr Tables kCrc32Tables = make_tables(0xEDB88320U);
constexpr Tables kCrc32cTables = make_tables(0x82F63B78U);

static_assert(kCrc32Tables[0][1] == 0x77073096U, "crc32 table");
static_assert(kCrc32cTables[0][1] == 0xF26B8303U, "crc32c table");

// All kernels take and return the internal (inverted) register value.
using Kernel = std::uint32_t (*)(std::uint32_t, const unsigned char*, std::size_t) noexcept;

std::uint32_t slicing_by_8(const Tables& t, std::uint32_t crc, const unsigned char* p,
                           std::size_t n) noexcept {
    while (n >= 8) {
        const std::uint32_t one = read_le<std::uint32_t>(p) ^ crc;
        const auto two = read_le<std::uint32_t>(p + 4);
        crc = t[7][one & 0xFFU] ^ t[6][(one >> 8U) & 0xFFU] ^ t[5][(one >> 16U) & 0xFFU] ^
              t[4][one >> 24U] ^ t[3][two & 0xFFU] ^ t[2][(two >> 8U) & 0xFFU] ^
              t[1][(two >> 16U) & 0xFFU] ^ t[0][two >> 24U];
        p += 8;
        n -= 8;
    }
    for (; n > 0; --n, ++p) {
        crc = t[0][(crc ^ *p) & 0xFFU] ^ (crc >> 8U);
    }
    return crc;
}

std::uint32_t crc32_tables(std::uint32_t crc, const unsigned char* p, std::size_t n) noexcept {
    return slicing_by_8(kCrc32Tables, crc, p, n);
}

std::uint32_t crc32c_tables(std::uint32_t crc, const unsigned char* p, std::size_t n) noexcept {
    return slicing_by_8(kCrc32cTables, crc, p, n);
}

#if DEGITX_ARCH_X86_FAMILY

DEGITX_TARGET_SSE42 std::uint32_t crc32c_sse42(std::uint32_t crc, const unsigned char* p,
                                               std::size_t n) noexcept {
#if DEGITX_ARCH_X64
    std::uint64_t wide = crc;
    for (; n >= 8; n -= 8, p += 8) {
        wide = _mm_crc32_u64(wide, read_le<std::uint64_t>(p));
    }
    auto narrow = static_cast<std::uint32_t>(wide);
#else
    // 32-bit x86 has no 64-bit form of the instruction: 4 bytes per step.
    std::uint32_t narrow = crc;
    for (; n >= 4; n -= 4, p += 4) {
        narrow = _mm_crc32_u32(narrow, read_le<std::uint32_t>(p));
    }
#endif
    for (; n > 0; --n, ++p) {
        narrow = _mm_crc32_u8(narrow, *p);
    }
    return narrow;
}

#elif DEGITX_HAS_ARM_CRC

DEGITX_TARGET_ARM_CRC std::uint32_t crc32_arm(std::uint32_t crc, const unsigned char* p,
                                              std::size_t n) noexcept {
    for (; n >= 8; n -= 8, p += 8) {
        crc = __crc32d(crc, read_le<std::uint64_t>(p));
    }
    for (; n > 0; --n, ++p) {
        crc = __crc32b(crc, *p);
    }
    return crc;
}

DEGITX_TARGET_ARM_CRC std::uint32_t crc32c_arm(std::uint32_t crc, const unsigned char* p,
                                               std::size_t n) noexcept {
    for (; n >= 8; n -= 8, p += 8) {
        crc = __crc32cd(crc, read_le<std::uint64_t>(p));
    }
    for (; n > 0; --n, ++p) {
        crc = __crc32cb(crc, *p);
    }
    return crc;
}

#endif

Kernel select_crc32() noexcept {
#if DEGITX_HAS_ARM_CRC
    if (detail::cpu_features().arm_crc32) {
        return &crc32_arm;
    }
#endif
    return &crc32_tables;
}

Kernel select_crc32c() noexcept {
#if DEGITX_ARCH_X86_FAMILY
    if (detail::cpu_features().sse42) {
        return &crc32c_sse42;
    }
#elif DEGITX_HAS_ARM_CRC
    if (detail::cpu_features().arm_crc32) {
        return &crc32c_arm;
    }
#endif
    return &crc32c_tables;
}

// Function-local statics rather than globals: other static initializers may checksum data
// before this translation unit's globals would be initialized.
Kernel crc32_kernel() noexcept {
    static const Kernel kKernel = select_crc32();
    return kKernel;
}

Kernel crc32c_kernel() noexcept {
    static const Kernel kKernel = select_crc32c();
    return kKernel;
}

std::uint32_t run(Kernel kernel, std::span<const std::byte> data, std::uint32_t crc) noexcept {
    const auto* bytes = reinterpret_cast<const unsigned char*>(data.data());
    return ~kernel(~crc, bytes, data.size());
}

} // namespace

std::uint32_t crc32(std::span<const std::byte> data, std::uint32_t crc) noexcept {
    return run(crc32_kernel(), data, crc);
}

std::uint32_t crc32c(std::span<const std::byte> data, std::uint32_t crc) noexcept {
    return run(crc32c_kernel(), data, crc);
}

namespace detail {

std::uint32_t crc32_portable(std::span<const std::byte> data, std::uint32_t crc) noexcept {
    return run(&crc32_tables, data, crc);
}

std::uint32_t crc32c_portable(std::span<const std::byte> data, std::uint32_t crc) noexcept {
    return run(&crc32c_tables, data, crc);
}

bool crc32_is_hardware() noexcept {
    return crc32_kernel() != &crc32_tables;
}

bool crc32c_is_hardware() noexcept {
    return crc32c_kernel() != &crc32c_tables;
}

} // namespace detail
} // namespace degitx
