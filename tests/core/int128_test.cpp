#include <degitx/core/detail/int128.hpp>
#include <degitx/core/random.hpp>

#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <limits>

namespace degitx::detail {
namespace {

constexpr std::uint64_t kMax = std::numeric_limits<std::uint64_t>::max();

struct Case {
    std::uint64_t a;
    std::uint64_t b;
    std::uint64_t low;
    std::uint64_t high;
};

// Carries out of every limb, including both carries of the middle column at once.
constexpr std::array kCases{
    Case{0, 0, 0, 0},
    Case{1, 1, 1, 0},
    Case{kMax, 1, kMax, 0},
    Case{kMax, kMax, 1, kMax - 1},
    Case{0xFFFFFFFFULL, 0xFFFFFFFFULL, 0xFFFFFFFE00000001ULL, 0},
    Case{0x100000000ULL, 0x100000000ULL, 0, 1},
    Case{0xFFFFFFFF00000000ULL, 0xFFFFFFFF00000000ULL, 0, 0xFFFFFFFE00000001ULL},
    Case{0x9E3779B97F4A7C15ULL, 0xBF58476D1CE4E5B9ULL, 0xD67411C46C86742DULL,
         0x7641F3080FF92329ULL},
};

consteval bool constant_cases_hold() {
    for (const Case& c : kCases) {
        const WideProduct p = multiply_wide(c.a, c.b);
        if (p.low != c.low || p.high != c.high) {
            return false;
        }
    }
    return true;
}
static_assert(constant_cases_hold());

TEST(MultiplyWide, KnownProducts) {
    for (const Case& c : kCases) {
        const WideProduct fast = multiply_wide(c.a, c.b);
        EXPECT_EQ(fast.low, c.low) << c.a << " * " << c.b;
        EXPECT_EQ(fast.high, c.high) << c.a << " * " << c.b;
        const WideProduct portable = multiply_wide_portable(c.a, c.b);
        EXPECT_EQ(portable.low, c.low) << c.a << " * " << c.b;
        EXPECT_EQ(portable.high, c.high) << c.a << " * " << c.b;
    }
}

// The run-time path of the target (__int128, _umul128, __umulh or limbs on 32-bit targets)
// agrees with the portable limb arithmetic everywhere.
TEST(MultiplyWide, MatchesPortableArithmetic) {
    Xoshiro256PlusPlus rng(12345);
    for (int i = 0; i < 100000; ++i) {
        const std::uint64_t a = rng();
        const std::uint64_t b = rng() >> (static_cast<unsigned>(i) % 64U);
        const WideProduct fast = multiply_wide(a, b);
        const WideProduct portable = multiply_wide_portable(a, b);
        ASSERT_EQ(fast.low, portable.low) << a << " * " << b;
        ASSERT_EQ(fast.high, portable.high) << a << " * " << b;
    }
}

} // namespace
} // namespace degitx::detail
