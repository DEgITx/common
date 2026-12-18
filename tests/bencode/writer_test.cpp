#include <degitx/bencode/bencode.hpp>

#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace {

namespace bencode = degitx::bencode;

TEST(BencodeWriterTest, Integers) {
    const auto encode = [](auto number) {
        std::string out;
        bencode::Writer w(out);
        w.value(number);
        EXPECT_TRUE(w.complete());
        return out;
    };
    EXPECT_EQ(encode(0), "i0e");
    EXPECT_EQ(encode(-7), "i-7e");
    EXPECT_EQ(encode(std::uint8_t{255}), "i255e");
    EXPECT_EQ(encode(std::int16_t{-300}), "i-300e");
    EXPECT_EQ(encode((std::numeric_limits<std::int64_t>::max)()), "i9223372036854775807e");
    EXPECT_EQ(encode((std::numeric_limits<std::int64_t>::min)()), "i-9223372036854775808e");
    // Bencode integers have no size limit; decode() reads the int64 range.
    EXPECT_EQ(encode((std::numeric_limits<std::uint64_t>::max)()), "i18446744073709551615e");
}

TEST(BencodeWriterTest, Strings) {
    std::string out;
    bencode::Writer w(out);
    w.begin_list();
    w.value("spam");
    w.value(std::string_view());
    w.value(std::string("a\0b", 3));
    const std::array<std::uint8_t, 3> bytes = {0x00, 0x7f, 0xff};
    w.value(bytes);
    const std::vector<std::byte> more(12, std::byte{'z'});
    w.value(std::span<const std::byte>(more));
    w.end_list();
    EXPECT_TRUE(w.complete());
    EXPECT_EQ(out, std::string("l4:spam0:3:a\0b3:\0\x7f\xff"
                               "12:zzzzzzzzzzzze",
                               35));
}

TEST(BencodeWriterTest, KrpcQueryIntoABytePacket) {
    std::vector<std::uint8_t> packet;
    bencode::Writer w(packet);
    EXPECT_FALSE(w.complete());
    w.begin_dict();
    w.key("a");
    w.begin_dict();
    w.key("id");
    w.value("abcdefghij0123456789");
    w.end_dict();
    w.key("q");
    w.value("ping");
    w.key("t");
    w.value("aa");
    w.key("y");
    w.value("q");
    EXPECT_FALSE(w.complete());
    w.end_dict();
    EXPECT_TRUE(w.complete());
    const std::string_view expected = "d1:ad2:id20:abcdefghij0123456789e1:q4:ping1:t2:aa1:y1:qe";
    EXPECT_EQ(std::string_view(reinterpret_cast<const char*>(packet.data()), packet.size()),
              expected);
}

TEST(BencodeWriterTest, AppendsToWhatIsThere) {
    std::vector<std::byte> out(2, std::byte{'#'});
    bencode::Writer w(out);
    w.begin_list();
    w.end_list();
    EXPECT_EQ(out.size(), 4U);
    EXPECT_EQ(out[2], std::byte{'l'});
    EXPECT_EQ(out[3], std::byte{'e'});
}

TEST(BencodeWriterTest, RawValuesAndRoundTrip) {
    const std::string metainfo =
        "d8:announce9:udp://x:14:infod6:lengthi7e4:name1:x12:piece lengthi16384e6:pieces0:ee";
    const degitx::Result<bencode::Document> doc = bencode::decode(metainfo);
    ASSERT_TRUE(doc);

    // Rebuild the file around the verbatim info dictionary.
    std::string out;
    bencode::Writer w(out);
    w.begin_dict();
    for (const auto& [key, value] : doc->root().items()) {
        w.key(key);
        w.raw(value.raw());
    }
    w.end_dict();
    EXPECT_EQ(out, metainfo);

    std::string info;
    bencode::Writer(info).raw(doc->root().find("info").raw());
    EXPECT_EQ(info, "d6:lengthi7e4:name1:x12:piece lengthi16384e6:pieces0:e");
}

TEST(BencodeWriterTest, MapKeysAreInByteOrder) {
    const std::map<std::string, int> fields = {{"\xff", 3}, {"b", 2}, {"a", 1}, {"", 0}};
    std::string out;
    bencode::Writer w(out);
    w.begin_dict();
    for (const auto& [key, number] : fields) {
        w.key(key);
        w.value(number);
    }
    w.end_dict();
    EXPECT_EQ(out, "d0:i0e1:ai1e1:bi2e1:\xffi3ee");
    EXPECT_TRUE(bencode::decode(out));
}

TEST(BencodeWriterTest, NestedEmptyContainers) {
    std::string out;
    bencode::Writer w(out);
    w.begin_list();
    w.begin_dict();
    w.end_dict();
    w.begin_list();
    w.begin_list();
    w.end_list();
    w.end_list();
    w.end_list();
    EXPECT_EQ(out, "ldelleee");
    EXPECT_TRUE(w.complete());
}

#if DEGITX_ASSERTS_ENABLED
TEST(BencodeWriterTest, MisuseIsADebugAssertion) {
    const auto keys = [](std::string_view first, std::string_view second) {
        std::string out;
        bencode::Writer w(out);
        w.begin_dict();
        w.key(first);
        w.value(1);
        w.key(second);
    };
    EXPECT_DEATH_IF_SUPPORTED(keys("b", "a"), "keys must ascend");
    EXPECT_DEATH_IF_SUPPORTED(keys("a", "a"), "keys must ascend");
    EXPECT_DEATH_IF_SUPPORTED(keys("ab", "a"), "keys must ascend");
    EXPECT_DEATH_IF_SUPPORTED(
        {
            std::string out;
            bencode::Writer w(out);
            w.begin_dict();
            w.value(1);
        },
        "a value where a key is expected");
    EXPECT_DEATH_IF_SUPPORTED(
        {
            std::string out;
            bencode::Writer w(out);
            w.begin_list();
            w.key("a");
        },
        "a key outside a dictionary");
    EXPECT_DEATH_IF_SUPPORTED(
        {
            std::string out;
            bencode::Writer w(out);
            w.begin_dict();
            w.key("a");
            w.end_dict();
        },
        "a key without a value");
    EXPECT_DEATH_IF_SUPPORTED(
        {
            std::string out;
            bencode::Writer w(out);
            w.begin_list();
            w.end_dict();
        },
        "does not match");
    EXPECT_DEATH_IF_SUPPORTED(
        {
            std::string out;
            bencode::Writer w(out);
            w.value(1);
            w.value(2);
        },
        "a second top-level value");
}
#endif

} // namespace
