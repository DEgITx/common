// degitx::compress: formats, streaming, limits and error paths.

#include <degitx/compress/compress.hpp>
#include <degitx/core/crc.hpp>

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace degitx::compress {
namespace {

// Text-like data: words from a small vocabulary, so it compresses like HTML or JSON.
std::string make_text(std::size_t size) {
    static constexpr std::string_view kWords[] = {"item",     "title", "<p>", "the", "feed", "news",
                                                  "\"url\":", "2026",  "of",  "a",   "\n"};
    std::string text;
    std::uint32_t state = 12345;
    while (text.size() < size) {
        state = (state * 1103515245U) + 12345U;
        text += kWords[(state >> 16U) % std::size(kWords)];
        text += ' ';
    }
    text.resize(size);
    return text;
}

// Incompressible data.
std::string make_noise(std::size_t size) {
    std::string bytes(size, '\0');
    std::uint64_t state = 0x9E3779B97F4A7C15ULL;
    for (char& c : bytes) {
        state ^= state << 13U;
        state ^= state >> 7U;
        state ^= state << 17U;
        c = static_cast<char>(state & 0xFFU);
    }
    return bytes;
}

// "hello" in a stored (uncompressed) deflate block: BFINAL=1, BTYPE=00, LEN, NLEN, data.
std::string stored_hello() {
    return std::string("\x01\x05\x00\xFA\xFF", 5) + "hello";
}

std::string le32(std::uint32_t value) {
    std::string out;
    for (int i = 0; i < 4; ++i) {
        out += static_cast<char>((value >> (8U * static_cast<unsigned>(i))) & 0xFFU);
    }
    return out;
}

// gzip framing written by hand (RFC 1952): magic, deflate, no flags, mtime 0, XFL 0, OS 255.
std::string gzip_member(std::string_view payload) {
    return std::string("\x1F\x8B\x08\x00\x00\x00\x00\x00\x00\xFF", 10) + stored_hello() +
           le32(crc32(payload)) + le32(static_cast<std::uint32_t>(payload.size()));
}

constexpr Format kFormats[] = {Format::raw, Format::zlib, Format::gzip};

TEST(CompressTest, RoundTripsEveryFormatAndLevel) {
    const std::vector<std::string> inputs = {"", "a", make_text(100'000), make_noise(70'000),
                                             std::string(300'000, '\0')};
    for (const Format format : kFormats) {
        for (const int level : {0, 1, 6, 9}) {
            for (const std::string& input : inputs) {
                const Result<std::string> packed =
                    compress(input, {.format = format, .level = level});
                ASSERT_TRUE(packed.has_value());
                const Result<std::string> unpacked = decompress(*packed, {.format = format});
                ASSERT_TRUE(unpacked.has_value()) << unpacked.error().message();
                EXPECT_EQ(*unpacked, input);
                // Format::detect recognizes the framing.
                EXPECT_EQ(decompress(*packed).value(), input);
            }
        }
    }
    const std::string text = make_text(100'000);
    EXPECT_LT(compress(text).value().size(), text.size() / 3);
    EXPECT_LT(compress(text, {.level = 9}).value().size(),
              compress(text, {.level = 1}).value().size());
}

TEST(CompressTest, ReadsHandMadeStreams) {
    EXPECT_EQ(decompress(stored_hello(), {.format = Format::raw}).value(), "hello");
    EXPECT_EQ(decompress(stored_hello()).value(), "hello"); // detected as raw
    // zlib.compress(b"hello"): header 78 9C, fixed Huffman codes, Adler-32 062C0215.
    const std::string zlib_hello("\x78\x9C\xCB\x48\xCD\xC9\xC9\x07\x00\x06\x2C\x02\x15", 13);
    EXPECT_EQ(decompress(zlib_hello, {.format = Format::zlib}).value(), "hello");
    EXPECT_EQ(decompress(zlib_hello).value(), "hello");
    EXPECT_EQ(decompress(gzip_member("hello"), {.format = Format::gzip}).value(), "hello");
    EXPECT_EQ(decompress(gzip_member("hello")).value(), "hello");
    const std::string stored = stored_hello();
    EXPECT_EQ(decompress(std::as_bytes(std::span{stored})).value(), "hello");
}

TEST(CompressTest, ConcatenatedGzipMembers) {
    const std::string two = gzip_member("hello") + gzip_member("hello");
    EXPECT_EQ(decompress(two).value(), "hellohello");
    const std::string mixed = gzip_member("hello") + compress("world").value();
    EXPECT_EQ(decompress(mixed).value(), "helloworld");
    // Anything but another member after the end is an error, for every format.
    EXPECT_EQ(decompress(gzip_member("hello") + "junk").error().code(), Errc::data_corrupted);
    EXPECT_EQ(decompress(compress("x", {.format = Format::zlib}).value() + "y").error().code(),
              Errc::data_corrupted);
    EXPECT_EQ(decompress(stored_hello() + "y", {.format = Format::raw}).error().code(),
              Errc::data_corrupted);
}

TEST(CompressTest, StreamsInAnySplit) {
    const std::string input = make_text(200'000);
    for (const Format format : kFormats) {
        const std::string packed = compress(input, {.format = format}).value();
        for (const std::size_t step : {std::size_t{1}, std::size_t{7}, std::size_t{4096}}) {
            Inflater inflater = Inflater::create({.format = Format::detect}).value();
            std::string out;
            for (std::size_t i = 0; i < packed.size(); i += step) {
                ASSERT_TRUE(
                    inflater.write(std::string_view{packed}.substr(i, step), out).has_value());
            }
            EXPECT_TRUE(inflater.done());
            ASSERT_TRUE(inflater.finish().has_value());
            EXPECT_EQ(out, input);
            EXPECT_EQ(inflater.total_out(), input.size());
        }

        Deflater deflater = Deflater::create({.format = format}).value();
        std::string streamed;
        for (std::size_t i = 0; i < input.size(); i += 1000) {
            ASSERT_TRUE(
                deflater.write(std::string_view{input}.substr(i, 1000), streamed).has_value());
        }
        ASSERT_TRUE(deflater.finish(streamed).has_value());
        EXPECT_EQ(deflater.total_in(), input.size());
        EXPECT_EQ(decompress(streamed, {.format = format}).value(), input);
    }
}

TEST(CompressTest, FlushMakesEverythingReadable) {
    Deflater deflater = Deflater::create({.format = Format::raw}).value();
    Inflater inflater = Inflater::create({.format = Format::raw}).value();
    std::string packed;
    std::string received;
    std::string sent;
    for (const std::string_view message : {"first message", "second", "", "third, the last"}) {
        const std::size_t before = packed.size();
        ASSERT_TRUE(deflater.write(message, packed).has_value());
        ASSERT_TRUE(deflater.flush(packed).has_value());
        sent += message;
        // The sync marker of RFC 7692 ends every flush that had something to flush (zlib
        // emits nothing for a second flush in a row).
        if (!message.empty()) {
            ASSERT_GE(packed.size(), before + 4);
            EXPECT_EQ(packed.substr(packed.size() - 4), std::string("\x00\x00\xFF\xFF", 4));
        }
        ASSERT_TRUE(inflater.write(std::string_view{packed}.substr(before), received).has_value());
        EXPECT_EQ(received, sent);
        EXPECT_FALSE(inflater.done());
    }
    EXPECT_EQ(inflater.finish().error().code(), Errc::data_corrupted); // never finished
}

TEST(CompressTest, OutputLimit) {
    const std::string zeros(8'000'000, '\0');
    const std::string bomb = compress(zeros, {.level = 9}).value();
    EXPECT_LT(bomb.size(), 20'000U);

    EXPECT_EQ(decompress(bomb, {.max_output = zeros.size()}).value().size(), zeros.size());
    const Result<std::string> over = decompress(bomb, {.max_output = zeros.size() - 1});
    ASSERT_FALSE(over.has_value());
    EXPECT_EQ(over.error().code(), Errc::limit_exceeded);

    Inflater inflater = Inflater::create({.max_output = 1000}).value();
    std::string out;
    EXPECT_EQ(inflater.write(bomb, out).error().code(), Errc::limit_exceeded);
    EXPECT_LE(out.size(), 1001U);
    EXPECT_LE(inflater.total_out(), 1001U);
    // A failed stream stays failed until reset().
    EXPECT_EQ(inflater.write(bomb, out).error().code(), Errc::invalid_state);
    EXPECT_EQ(inflater.finish().error().code(), Errc::invalid_state);
    inflater.reset();
    out.clear();
    ASSERT_TRUE(inflater.write(compress("small").value(), out).has_value());
    ASSERT_TRUE(inflater.finish().has_value());
    EXPECT_EQ(out, "small");

    EXPECT_EQ(decompress(compress("").value(), {.max_output = 0}).value(), "");
    EXPECT_EQ(decompress(compress("x").value(), {.max_output = 0}).error().code(),
              Errc::limit_exceeded);
}

TEST(CompressTest, CorruptAndTruncatedData) {
    const std::string input = make_text(50'000);
    for (const Format format : kFormats) {
        const std::string packed = compress(input, {.format = format}).value();
        const Result<std::string> truncated =
            decompress(std::string_view{packed}.substr(0, packed.size() - 1), {.format = format});
        ASSERT_FALSE(truncated.has_value());
        EXPECT_EQ(truncated.error().code(), Errc::data_corrupted);

        // A wrong checksum (in the trailer) or broken codes in the middle.
        for (const std::size_t at : {packed.size() - 5, packed.size() / 2}) {
            if (format == Format::raw && at == packed.size() - 5) {
                continue; // raw data has no checksum
            }
            std::string damaged = packed;
            damaged[at] = static_cast<char>(damaged[at] ^ 0x5A);
            const Result<std::string> result = decompress(damaged, {.format = format});
            if (result) {
                EXPECT_NE(*result, input) << "damage at " << at << " went unnoticed";
            } else {
                EXPECT_EQ(result.error().code(), Errc::data_corrupted) << result.error().message();
            }
        }
    }
    const Result<std::string> bad_header = decompress("\x1F\x8B garbage", {});
    ASSERT_FALSE(bad_header.has_value());
    EXPECT_EQ(bad_header.error().code(), Errc::data_corrupted);
    EXPECT_EQ(bad_header.error().domain(), ErrorDomain::zlib);
    EXPECT_EQ(decompress("not compressed at all", {.format = Format::zlib}).error().code(),
              Errc::data_corrupted);

    // A gzip trailer that claims 4 GiB: the size is only a reservation hint (bounded by the
    // limit and the input), and zlib checks it against the data.
    std::string lying = gzip_member("hello");
    lying.replace(lying.size() - 4, 4, "\xFF\xFF\xFF\xFF");
    EXPECT_EQ(decompress(lying).error().code(), Errc::data_corrupted);

    EXPECT_EQ(decompress("").error().code(), Errc::data_corrupted);
    EXPECT_EQ(decompress("\x1F").error().code(), Errc::data_corrupted);
    EXPECT_EQ(decompress("", {.format = Format::gzip}).error().code(), Errc::data_corrupted);
}

TEST(CompressTest, WindowBits) {
    const std::string input = make_text(100'000);
    const std::string small = compress(input, {.format = Format::raw, .window_bits = 9}).value();
    EXPECT_EQ(decompress(small, {.format = Format::raw, .window_bits = 9}).value(), input);
    // A zlib stream that needs a 32 KiB window does not fit a 512-byte one.
    const std::string large = compress(input, {.format = Format::zlib}).value();
    EXPECT_EQ(decompress(large, {.window_bits = 9}).error().code(), Errc::data_corrupted);
}

TEST(CompressTest, RejectsBadOptions) {
    EXPECT_EQ(Inflater::create({.window_bits = 7}).error().code(), Errc::invalid_argument);
    EXPECT_EQ(Inflater::create({.window_bits = 16}).error().code(), Errc::invalid_argument);
    EXPECT_EQ(Deflater::create({.level = 10}).error().code(), Errc::invalid_argument);
    EXPECT_EQ(Deflater::create({.level = -1}).error().code(), Errc::invalid_argument);
    EXPECT_EQ(Deflater::create({.window_bits = 8}).error().code(), Errc::invalid_argument);
    EXPECT_EQ(Deflater::create({.format = Format::detect}).error().code(), Errc::invalid_argument);
    EXPECT_EQ(compress("x", {.level = 42}).error().code(), Errc::invalid_argument);
    EXPECT_EQ(decompress("x", {.window_bits = 0}).error().code(), Errc::invalid_argument);
}

TEST(CompressTest, StreamsAreMovableAndReusable) {
    Deflater deflater = Deflater::create().value();
    std::string packed;
    ASSERT_TRUE(deflater.write("abc", packed).has_value());
    Deflater moved = std::move(deflater);
    ASSERT_TRUE(moved.write("def", packed).has_value());
    ASSERT_TRUE(moved.finish(packed).has_value());
    EXPECT_EQ(decompress(packed).value(), "abcdef");
    // Finished: only reset() continues.
    EXPECT_EQ(moved.write("x", packed).error().code(), Errc::invalid_state);
    EXPECT_EQ(moved.flush(packed).error().code(), Errc::invalid_state);
    EXPECT_EQ(moved.finish(packed).error().code(), Errc::invalid_state);
    moved.reset();
    EXPECT_EQ(moved.total_in(), 0U);
    std::string second;
    ASSERT_TRUE(moved.write("again", second).has_value());
    ASSERT_TRUE(moved.finish(second).has_value());
    EXPECT_EQ(decompress(second).value(), "again");

    Inflater inflater = Inflater::create().value();
    std::string out;
    ASSERT_TRUE(inflater.write(std::string_view{second}.substr(0, 5), out).has_value());
    Inflater other = std::move(inflater);
    ASSERT_TRUE(other.write(std::string_view{second}.substr(5), out).has_value());
    ASSERT_TRUE(other.finish().has_value());
    EXPECT_EQ(out, "again");
}

} // namespace
} // namespace degitx::compress
