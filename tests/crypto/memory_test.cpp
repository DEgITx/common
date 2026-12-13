// secure_zero and constant_time_equal: results (timing is not testable in a unit test; the
// implementation keeps the loop free of data-dependent exits, see memory.cpp).

#include <degitx/crypto/memory.hpp>

#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "crypto/helpers.hpp"

namespace degitx::crypto {
namespace {

using test::pattern;

TEST(SecureZeroTest, ZeroesExactlyTheSpan) {
    std::vector<std::byte> data = pattern(100);
    const std::vector<std::byte> original = data;
    secure_zero(std::span{data}.subspan(10, 50));
    for (std::size_t i = 0; i < data.size(); ++i) {
        const bool inside = i >= 10 && i < 60;
        EXPECT_EQ(data[i], inside ? std::byte{0} : original[i]) << i;
    }
}

TEST(SecureZeroTest, EmptySpanIsFine) {
    secure_zero({});
    std::array<std::byte, 1> one{std::byte{7}};
    secure_zero(std::span{one}.first(0));
    EXPECT_EQ(one[0], std::byte{7});
}

TEST(SecureZeroTest, WipesAnObject) {
    struct Key {
        std::array<std::uint64_t, 4> words{1, 2, 3, 4};
    };
    Key key;
    detail::secure_zero_object(key);
    EXPECT_EQ(key.words, (std::array<std::uint64_t, 4>{}));
}

TEST(ConstantTimeEqualTest, EqualAndUnequal) {
    // Every length up to a few words, and a difference at every position: the 8-byte loop,
    // the byte tail and the boundary between them.
    for (std::size_t size = 0; size <= 40; ++size) {
        const std::vector<std::byte> a = pattern(size);
        std::vector<std::byte> b = a;
        EXPECT_TRUE(constant_time_equal(a, b)) << size;
        for (std::size_t i = 0; i < size; ++i) {
            for (const std::byte flip : {std::byte{0x01}, std::byte{0x80}, std::byte{0xff}}) {
                b[i] ^= flip;
                EXPECT_FALSE(constant_time_equal(a, b)) << size << " " << i;
                b[i] ^= flip;
            }
        }
    }
}

TEST(ConstantTimeEqualTest, DifferentLengthsAreUnequal) {
    const std::vector<std::byte> data = pattern(16);
    EXPECT_FALSE(constant_time_equal(data, std::span{data}.first(15)));
    EXPECT_FALSE(constant_time_equal({}, std::span{data}.first(1)));
    EXPECT_TRUE(constant_time_equal({}, {}));
}

} // namespace
} // namespace degitx::crypto
