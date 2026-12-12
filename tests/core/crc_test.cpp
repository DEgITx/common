#include <degitx/core/crc.hpp>

#include <gtest/gtest.h>

#include <cstdint>
#include <random>
#include <span>
#include <string>
#include <vector>

namespace {

template <class... Args>
concept CanCrc32 = requires(Args... args) { degitx::crc32(args...); };
static_assert(!CanCrc32<const char*, std::size_t>);
static_assert(CanCrc32<std::string_view, std::uint32_t>);

TEST(Crc, StandardCheckValues) {
    EXPECT_EQ(degitx::crc32("123456789"), 0xCBF43926U);
    EXPECT_EQ(degitx::crc32c("123456789"), 0xE3069283U);
    EXPECT_EQ(degitx::crc32(""), 0U);
    EXPECT_EQ(degitx::crc32c(""), 0U);
    EXPECT_EQ(degitx::crc32("The quick brown fox jumps over the lazy dog"), 0x414FA339U);
    // RFC 3720 (iSCSI) B.4: 32 bytes of zeros / of 0xFF.
    EXPECT_EQ(degitx::crc32c(std::string(32, '\0')), 0x8A9136AAU);
    EXPECT_EQ(degitx::crc32c(std::string(32, '\xFF')), 0x62A8AB43U);
}

TEST(Crc, ChainingEqualsOneShot) {
    const std::string data = "chained checksum over several pieces of input";
    for (std::size_t split = 0; split <= data.size(); ++split) {
        const std::string_view head{data.data(), split};
        const std::string_view tail{data.data() + split, data.size() - split};
        EXPECT_EQ(degitx::crc32(tail, degitx::crc32(head)), degitx::crc32(data)) << split;
        EXPECT_EQ(degitx::crc32c(tail, degitx::crc32c(head)), degitx::crc32c(data)) << split;
    }
}

TEST(Crc, DispatchedMatchesPortableOnRandomInput) {
    std::vector<std::byte> buffer(5000);
    std::mt19937 rng(11);
    for (std::byte& b : buffer) {
        b = static_cast<std::byte>(rng());
    }
    for (std::size_t offset = 0; offset < 8; ++offset) {
        for (std::size_t len : {0U, 1U, 7U, 8U, 9U, 15U, 64U, 1000U, 4096U}) {
            const std::span<const std::byte> data{buffer.data() + offset, len};
            EXPECT_EQ(degitx::crc32(data, 0x1234U), degitx::detail::crc32_portable(data, 0x1234U))
                << offset << "/" << len;
            EXPECT_EQ(degitx::crc32c(data, 0x5678U), degitx::detail::crc32c_portable(data, 0x5678U))
                << offset << "/" << len;
        }
    }
    RecordProperty("crc32_hardware", degitx::detail::crc32_is_hardware() ? "yes" : "no");
    RecordProperty("crc32c_hardware", degitx::detail::crc32c_is_hardware() ? "yes" : "no");
}

} // namespace
