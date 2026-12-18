#include <degitx/core/endian.hpp>

#include <gtest/gtest.h>

#include <array>
#include <cstdint>

namespace {

static_assert(degitx::byteswap(std::uint16_t{0x1234}) == 0x3412);
static_assert(degitx::byteswap(std::uint32_t{0x12345678}) == 0x78563412U);
static_assert(degitx::byteswap(std::uint64_t{0x0102030405060708}) == 0x0807060504030201ULL);
static_assert(degitx::byteswap(std::int16_t{-2}) == std::int16_t{-257}); // 0xFFFE -> 0xFEFF
static_assert(degitx::byteswap(std::uint8_t{0xAB}) == 0xAB);
static_assert(degitx::to_be(std::uint32_t{1}) == 0x01000000U);
static_assert(degitx::from_le(std::uint32_t{7}) == 7U);

TEST(Endian, RuntimeByteswapMatchesConstexpr) {
    volatile std::uint64_t value = 0x0102030405060708ULL;
    EXPECT_EQ(degitx::byteswap(static_cast<std::uint64_t>(value)), 0x0807060504030201ULL);
    volatile std::uint32_t value32 = 0xA1B2C3D4U;
    EXPECT_EQ(degitx::byteswap(static_cast<std::uint32_t>(value32)), 0xD4C3B2A1U);
    volatile std::int16_t value16 = 0x0102;
    EXPECT_EQ(degitx::byteswap(static_cast<std::int16_t>(value16)), 0x0201);
}

TEST(Endian, UnalignedLoadAndStore) {
    std::array<unsigned char, 16> buffer{};
    // Offset 1 is misaligned for every multi-byte type.
    degitx::write_be<std::uint32_t>(buffer.data() + 1, 0x11223344U);
    EXPECT_EQ(buffer[1], 0x11);
    EXPECT_EQ(buffer[4], 0x44);
    EXPECT_EQ(degitx::read_be<std::uint32_t>(buffer.data() + 1), 0x11223344U);
    EXPECT_EQ(degitx::read_le<std::uint32_t>(buffer.data() + 1), 0x44332211U);

    degitx::write_le<std::uint64_t>(buffer.data() + 3, 0x0102030405060708ULL);
    EXPECT_EQ(buffer[3], 0x08);
    EXPECT_EQ(buffer[10], 0x01);
    EXPECT_EQ(degitx::read_le<std::uint64_t>(buffer.data() + 3), 0x0102030405060708ULL);

    degitx::write_be<std::int16_t>(buffer.data() + 11, -2);
    EXPECT_EQ(buffer[11], 0xFF);
    EXPECT_EQ(buffer[12], 0xFE);
    EXPECT_EQ(degitx::read_be<std::int16_t>(buffer.data() + 11), -2);
}

} // namespace
