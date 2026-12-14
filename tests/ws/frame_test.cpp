// ws frames: headers in their shortest form, masking, whole frames (the examples of RFC 6455
// §5.7) and close frames.

#include <degitx/ws/frame.hpp>

#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <span>
#include <string>
#include <string_view>

namespace degitx::ws {
namespace {

// RFC 6455 §5.7's masking key.
constexpr MaskKey kKey{std::byte{0x37}, std::byte{0xfa}, std::byte{0x21}, std::byte{0x3d}};

std::string bytes(std::initializer_list<int> values) {
    std::string out;
    for (const int v : values) {
        out.push_back(static_cast<char>(v));
    }
    return out;
}

std::string frame(Opcode opcode, std::string_view payload, const FrameOptions& options = {}) {
    std::string out;
    append_frame(out, opcode, payload, options);
    return out;
}

TEST(FrameTest, RfcExamples) {
    EXPECT_EQ(frame(Opcode::text, "Hello"), bytes({0x81, 0x05, 0x48, 0x65, 0x6c, 0x6c, 0x6f}));
    EXPECT_EQ(frame(Opcode::text, "Hello", {.mask = kKey}),
              bytes({0x81, 0x85, 0x37, 0xfa, 0x21, 0x3d, 0x7f, 0x9f, 0x4d, 0x51, 0x58}));
    EXPECT_EQ(frame(Opcode::text, "Hel", {.fin = false}), bytes({0x01, 0x03, 0x48, 0x65, 0x6c}));
    EXPECT_EQ(frame(Opcode::continuation, "lo"), bytes({0x80, 0x02, 0x6c, 0x6f}));
    EXPECT_EQ(frame(Opcode::ping, "Hello"), bytes({0x89, 0x05, 0x48, 0x65, 0x6c, 0x6c, 0x6f}));
    EXPECT_EQ(frame(Opcode::pong, "Hello", {.mask = kKey}),
              bytes({0x8a, 0x85, 0x37, 0xfa, 0x21, 0x3d, 0x7f, 0x9f, 0x4d, 0x51, 0x58}));
    EXPECT_EQ(frame(Opcode::binary, std::string(256, 'x')).substr(0, 4),
              bytes({0x82, 0x7E, 0x01, 0x00}));
    EXPECT_EQ(frame(Opcode::binary, std::string(65536, 'x')).substr(0, 10),
              bytes({0x82, 0x7F, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00}));
}

TEST(FrameTest, HeaderLengthsUseTheShortestForm) {
    std::array<char, kMaxHeaderSize> header{};
    struct Case {
        std::uint64_t size;
        std::size_t length;
    };
    for (const Case c : {Case{0, 2}, Case{125, 2}, Case{126, 4}, Case{65535, 4}, Case{65536, 10},
                         Case{std::uint64_t{1} << 40U, 10}}) {
        EXPECT_EQ(write_header(Opcode::binary, c.size, {}, header), c.length) << c.size;
        EXPECT_EQ(write_header(Opcode::binary, c.size, {.mask = kKey}, header), c.length + 4)
            << c.size;
    }
    ASSERT_EQ(write_header(Opcode::binary, std::uint64_t{1} << 40U, {}, header), 10U);
    EXPECT_EQ(std::string_view(header.data(), 10),
              bytes({0x82, 0x7F, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00}));
}

TEST(FrameTest, MaskingInPiecesMatchesByteByByte) {
    std::string data;
    for (int i = 0; i < 64; ++i) {
        data.push_back(static_cast<char>(i * 7 + 3));
    }
    std::string expected = data;
    for (std::size_t i = 0; i < expected.size(); ++i) {
        expected[i] = static_cast<char>(static_cast<std::byte>(expected[i]) ^ kKey[i % 4]);
    }
    // Every split into two pieces, each masked with its offset.
    for (std::size_t split = 0; split <= data.size(); ++split) {
        std::string masked = data;
        apply_mask(std::span(masked).first(split), kKey);
        apply_mask(std::span(masked).subspan(split), kKey, split);
        EXPECT_EQ(masked, expected) << split;
        apply_mask(masked, kKey); // masking twice restores the data
        EXPECT_EQ(masked, data);
    }
}

TEST(FrameTest, CloseFrames) {
    std::string out;
    ASSERT_TRUE(append_close(out, kCloseNormal, "bye"));
    EXPECT_EQ(out, bytes({0x88, 0x05, 0x03, 0xE8, 'b', 'y', 'e'}));
    out.clear();
    // A default (null) reason: regression for memcpy from a null pointer (UBSan).
    ASSERT_TRUE(append_close(out, kCloseNormal));
    EXPECT_EQ(out, bytes({0x88, 0x02, 0x03, 0xE8}));
    out.clear();
    ASSERT_TRUE(append_close(out, 4000, "", kKey));
    EXPECT_EQ(out.size(), 2U + 4U + 2U);

    EXPECT_EQ(append_close(out, kCloseNoStatus).error().code(), Errc::invalid_argument);
    EXPECT_EQ(append_close(out, kCloseAbnormal).error().code(), Errc::invalid_argument);
    EXPECT_EQ(append_close(out, 2999).error().code(), Errc::invalid_argument);
    EXPECT_EQ(append_close(out, kCloseNormal, std::string(124, 'r')).error().code(),
              Errc::invalid_argument);
    EXPECT_TRUE(append_close(out, kCloseNormal, std::string(123, 'r')));
    EXPECT_EQ(append_close(out, kCloseNormal, "\xFF").error().code(), Errc::invalid_argument);
}

TEST(FrameTest, CloseCodes) {
    for (const std::uint16_t code : std::initializer_list<std::uint16_t>{
             1000, 1001, 1002, 1003, 1007, 1008, 1009, 1010, 1011, 1012, 1013, 1014, 3000, 4999}) {
        EXPECT_TRUE(is_valid_close_code(code)) << code;
    }
    for (const std::uint16_t code : std::initializer_list<std::uint16_t>{
             0, 999, 1004, 1005, 1006, 1015, 1016, 2000, 2999, 5000}) {
        EXPECT_FALSE(is_valid_close_code(code)) << code;
    }
    EXPECT_TRUE(is_control(Opcode::close));
    EXPECT_TRUE(is_control(Opcode::ping));
    EXPECT_FALSE(is_control(Opcode::text));
    EXPECT_FALSE(is_control(Opcode::continuation));
}

} // namespace
} // namespace degitx::ws
