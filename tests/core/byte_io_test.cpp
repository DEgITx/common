#include <degitx/core/byte_io.hpp>

#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace {

using degitx::ByteReader;
using degitx::ByteWriter;

TEST(ByteReader, ReadsInBothByteOrders) {
    const std::string data("\x01\x02\x03\x04\x05\x06\x07\x08\x09", 9);
    ByteReader reader{data};
    EXPECT_EQ(reader.read_be<std::uint16_t>(), 0x0102);
    EXPECT_EQ(reader.read_le<std::uint16_t>(), 0x0403);
    EXPECT_EQ(reader.read_be<std::uint32_t>(), 0x05060708U);
    EXPECT_EQ(reader.read_le<std::uint8_t>(), 0x09);
    EXPECT_TRUE(reader.empty());
    EXPECT_EQ(reader.position(), 9U);
}

TEST(ByteReader, FailedReadDoesNotConsume) {
    const std::string data("\xAA\xBB\xCC", 3);
    ByteReader reader{data};
    EXPECT_FALSE(reader.read_be<std::uint32_t>().has_value());
    EXPECT_EQ(reader.position(), 0U);
    EXPECT_FALSE(reader.read_bytes(4).has_value());
    EXPECT_FALSE(reader.read_string(4).has_value());
    EXPECT_FALSE(reader.skip(4));
    EXPECT_EQ(reader.remaining(), 3U);
    EXPECT_EQ(reader.read_be<std::uint16_t>(), 0xAABB);
    EXPECT_EQ(reader.remaining_bytes().size(), 1U);
}

TEST(ByteReader, ViewsAndSkips) {
    const std::string data = "headerPAYLOADtail";
    ByteReader reader{data};
    EXPECT_TRUE(reader.skip(6));
    const auto payload = reader.read_string(7);
    ASSERT_TRUE(payload.has_value());
    EXPECT_EQ(*payload, "PAYLOAD");
    EXPECT_EQ(payload->data(), data.data() + 6); // a view, not a copy
    const auto tail = reader.read_bytes(4);
    ASSERT_TRUE(tail.has_value());
    EXPECT_EQ(tail->size(), 4U);
    EXPECT_TRUE(reader.read_bytes(0).has_value()); // zero bytes are always available
}

TEST(ByteReader, EmptyAndDefault) {
    ByteReader reader;
    EXPECT_TRUE(reader.empty());
    EXPECT_FALSE(reader.read_le<std::uint8_t>().has_value());
    EXPECT_TRUE(reader.skip(0));
}

TEST(ByteWriter, WritesUntilFullWithoutPartialWrites) {
    std::array<std::byte, 7> buffer{};
    ByteWriter writer{buffer};
    EXPECT_TRUE(writer.write_be<std::uint32_t>(0x01020304U));
    EXPECT_TRUE(writer.write_le<std::uint16_t>(0x0605));
    EXPECT_FALSE(writer.write_be<std::uint16_t>(0xFFFF)); // 1 byte left
    EXPECT_EQ(writer.position(), 6U);
    EXPECT_FALSE(writer.write_string("ab"));
    EXPECT_TRUE(writer.write_string("z"));
    EXPECT_EQ(writer.remaining(), 0U);
    EXPECT_TRUE(writer.write_bytes({}));
    const auto written = writer.written();
    ASSERT_EQ(written.size(), 7U);
    EXPECT_EQ(written[0], std::byte{0x01});
    EXPECT_EQ(written[3], std::byte{0x04});
    EXPECT_EQ(written[4], std::byte{0x05});
    EXPECT_EQ(written[6], std::byte{'z'});
}

TEST(ByteWriter, RoundTripsWithReader) {
    std::array<std::byte, 32> buffer{};
    ByteWriter writer{buffer};
    ASSERT_TRUE(writer.write_be<std::int64_t>(-5));
    ASSERT_TRUE(writer.write_le<std::int32_t>(-70000));
    ASSERT_TRUE(writer.write_string("ok"));
    ByteReader reader{writer.written()};
    EXPECT_EQ(reader.read_be<std::int64_t>(), -5);
    EXPECT_EQ(reader.read_le<std::int32_t>(), -70000);
    EXPECT_EQ(reader.read_string(2), "ok");
    EXPECT_TRUE(reader.empty());
}

TEST(Append, GrowsByteContainers) {
    std::string text = "x";
    degitx::append_be<std::uint16_t>(text, 0x4142);
    degitx::append_le<std::uint16_t>(text, 0x4344);
    EXPECT_EQ(text, "xABDC");

    std::vector<std::uint8_t> bytes;
    degitx::append_be<std::uint32_t>(bytes, 0xDEADBEEFU);
    degitx::append_bytes(bytes, std::as_bytes(std::span{text.data(), 2}));
    EXPECT_EQ(bytes, (std::vector<std::uint8_t>{0xDE, 0xAD, 0xBE, 0xEF, 'x', 'A'}));

    std::vector<std::byte> raw;
    degitx::append_le<std::uint64_t>(raw, 1);
    EXPECT_EQ(raw.size(), 8U);
    EXPECT_EQ(raw[0], std::byte{1});
}

} // namespace
