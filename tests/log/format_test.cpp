#include <degitx/core/utf8.hpp>
#include <degitx/log/sink.hpp>

#include <gtest/gtest.h>

#include <string>
#include <string_view>

namespace degitx::log {
namespace {

DEGITX_LOG_CATEGORY(kFormatNet, "net");

std::string escaped(std::string_view message) {
    std::string out;
    append_escaped(out, message);
    return out;
}

Record sample(Level level, std::string_view message) {
    return Record{
        .level = level,
        .category = &kFormatNet,
        .time = make_utc_time(2026, 12, 13, 10, 15, 30, 123'456).value(),
        .thread_id = 18244,
        .message = message,
        .file = "src/net\\socket.cpp",
        .line = 42,
    };
}

std::string line(const Record& record, const LineFormat& format = {}) {
    std::string out;
    append_line(out, record, format);
    return out;
}

TEST(LogFormatTest, Timestamp) {
    std::string out;
    append_timestamp(out, make_utc_time(2026, 12, 13, 10, 15, 30, 123'999).value());
    EXPECT_EQ(out, "2026-12-13T10:15:30.123Z");
    out.clear();
    append_timestamp(out, make_utc_time(1, 2, 3).value());
    EXPECT_EQ(out, "0001-02-03T00:00:00.000Z");
}

TEST(LogFormatTest, PlainTextIsUnchanged) {
    EXPECT_EQ(escaped(""), "");
    EXPECT_EQ(escaped("connected to 192.0.2.1:443 {ok} \\ \"x\""),
              "connected to 192.0.2.1:443 {ok} \\ \"x\"");
    EXPECT_EQ(escaped("привет, € и 😀"), "привет, € и 😀");
}

TEST(LogFormatTest, ControlCharactersAreEscaped) {
    // A message cannot start a forged record on a new line...
    EXPECT_EQ(escaped("a\nb\r\nc\td"), "a\\nb\\r\\nc\\td");
    EXPECT_EQ(escaped("x\n2026-12-13T00:00:00.000Z ERROR [1] auth: fake"),
              "x\\n2026-12-13T00:00:00.000Z ERROR [1] auth: fake");
    // ...or drive a terminal.
    EXPECT_EQ(escaped("\x1b[31mred\x1b[0m"), "\\x1b[31mred\\x1b[0m");
    EXPECT_EQ(escaped(std::string_view("nul\0end", 7)), "nul\\x00end");
    EXPECT_EQ(escaped("\x7f\x01"), "\\x7f\\x01");
    EXPECT_EQ(escaped(std::string("\xc2\x9b") + "31m"), "\\u{9b}31m"); // C1 CSI
    EXPECT_EQ(escaped("\xc2\x85"), "\\u{85}");                         // C1 NEL
    EXPECT_EQ(escaped("\xc2\xa0"), "\xc2\xa0");                        // U+00A0 is not a control
}

TEST(LogFormatTest, InvalidUtf8IsReplaced) {
    EXPECT_EQ(escaped(std::string("a\xff") + "b"), std::string("a\xef\xbf\xbd") + "b");
    EXPECT_EQ(escaped("\xe2\x82"), "\xef\xbf\xbd"); // truncated sequence
    EXPECT_EQ(escaped("\xed\xa0\x80"), "\xef\xbf\xbd\xef\xbf\xbd\xef\xbf\xbd"); // surrogate
    EXPECT_TRUE(utf8_is_valid(escaped("\xc0\xaf\xf8\x88\x80\x80\x80")));
}

TEST(LogFormatTest, DefaultLine) {
    EXPECT_EQ(line(sample(Level::info, "hello")),
              "2026-12-13T10:15:30.123Z INFO  [18244] net: hello\n");
    EXPECT_EQ(line(sample(Level::error, "x")), "2026-12-13T10:15:30.123Z ERROR [18244] net: x\n");
    EXPECT_EQ(line(sample(Level::warn, "a\nb")),
              "2026-12-13T10:15:30.123Z WARN  [18244] net: a\\nb\n");
}

TEST(LogFormatTest, SelectedFields) {
    const Record record = sample(Level::debug, "m");
    EXPECT_EQ(line(record, {.time = false, .level = false, .thread = false}), "net: m\n");
    EXPECT_EQ(line(record, {.time = false, .thread = false, .source = true}),
              "DEBUG net: m (socket.cpp:42)\n");
    EXPECT_EQ(line(record, {.time = false, .thread = false, .color = true}),
              "\x1b[36mDEBUG\x1b[0m net: m\n");
    EXPECT_EQ(line(record, {.level = false, .thread = false, .color = true}),
              "\x1b[2m2026-12-13T10:15:30.123Z\x1b[0m net: m\n");
}

TEST(LogFormatTest, LevelLabels) {
    EXPECT_EQ(level_label(Level::trace), "TRACE");
    EXPECT_EQ(level_label(Level::debug), "DEBUG");
    EXPECT_EQ(level_label(Level::info), "INFO");
    EXPECT_EQ(level_label(Level::warn), "WARN");
    EXPECT_EQ(level_label(Level::error), "ERROR");
    EXPECT_EQ(level_label(Level::off), "OFF");
}

} // namespace
} // namespace degitx::log
