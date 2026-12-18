#include <degitx/bencode/document.hpp>
#include <degitx/core/arena.hpp>

#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

namespace bencode = degitx::bencode;
using degitx::Errc;

std::string_view text(std::span<const std::byte> bytes) {
    return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
}

bencode::Document must_decode(std::string_view input, const bencode::DecodeOptions& options = {}) {
    degitx::Result<bencode::Document> doc = bencode::decode(input, options);
    EXPECT_TRUE(doc.has_value()) << input << ": " << (doc ? "" : doc.error().message());
    return doc ? std::move(*doc) : bencode::Document{};
}

// The error message of a rejected input ("" if it decodes).
std::string rejection(std::string_view input, const bencode::DecodeOptions& options = {}) {
    degitx::Result<bencode::Document> doc = bencode::decode(input, options);
    if (doc) {
        return "";
    }
    EXPECT_EQ(doc.error().code(), Errc::parse_error) << input;
    return std::string(doc.error().message());
}

TEST(BencodeDecodeTest, Integers) {
    const std::array<std::pair<std::string_view, std::int64_t>, 7> cases = {{
        {"i0e", 0},
        {"i7e", 7},
        {"i-7e", -7},
        {"i1234567890e", 1234567890},
        {"i9223372036854775807e", (std::numeric_limits<std::int64_t>::max)()},
        {"i-9223372036854775808e", (std::numeric_limits<std::int64_t>::min)()},
        {"i1000000000000000000e", 1'000'000'000'000'000'000},
    }};
    for (const auto& [input, expected] : cases) {
        const bencode::Document doc = must_decode(input);
        ASSERT_TRUE(doc.root().is_integer()) << input;
        EXPECT_EQ(doc.root().type(), bencode::Type::integer);
        EXPECT_EQ(doc.root().as_integer(), expected) << input;
        EXPECT_EQ(doc.root().get_integer(), expected);
        EXPECT_EQ(doc.root().get_string(), std::nullopt);
        EXPECT_EQ(doc.root().size(), 0U);
        EXPECT_EQ(text(doc.root().raw()), input);
    }
}

TEST(BencodeDecodeTest, NonCanonicalOrBrokenIntegers) {
    EXPECT_EQ(rejection("i-0e"), "invalid bencode at offset 2: negative zero");
    EXPECT_EQ(rejection("i03e"), "invalid bencode at offset 1: leading zero");
    EXPECT_EQ(rejection("i-03e"), "invalid bencode at offset 2: negative zero");
    EXPECT_EQ(rejection("ie"), "invalid bencode at offset 1: expected a digit");
    EXPECT_EQ(rejection("i-e"), "invalid bencode at offset 2: expected a digit");
    EXPECT_EQ(rejection("i12"), "invalid bencode at offset 3: unexpected end of input");
    EXPECT_EQ(rejection("i"), "invalid bencode at offset 1: unexpected end of input");
    EXPECT_EQ(rejection("i1x"), "invalid bencode at offset 2: expected 'e' after the integer");
    EXPECT_EQ(rejection("i+1e"), "invalid bencode at offset 1: expected a digit");
    EXPECT_EQ(rejection("i 1e"), "invalid bencode at offset 1: expected a digit");
    EXPECT_EQ(rejection("i9223372036854775808e"),
              "invalid bencode at offset 0: integer out of the int64 range");
    EXPECT_EQ(rejection("i-9223372036854775809e"),
              "invalid bencode at offset 0: integer out of the int64 range");
    EXPECT_EQ(rejection("i99999999999999999999e"),
              "invalid bencode at offset 0: integer out of the int64 range");
    EXPECT_EQ(rejection("i18446744073709551616e"),
              "invalid bencode at offset 0: integer out of the int64 range");
}

TEST(BencodeDecodeTest, Strings) {
    const bencode::Document empty = must_decode("0:");
    EXPECT_EQ(empty.root().as_string(), "");
    EXPECT_EQ(empty.root().size(), 0U);

    const bencode::Document spam = must_decode("4:spam");
    EXPECT_TRUE(spam.root().is_string());
    EXPECT_EQ(spam.root().as_string(), "spam");
    EXPECT_EQ(spam.root().get_string(), "spam");
    EXPECT_EQ(spam.root().get_integer(), std::nullopt);
    EXPECT_EQ(spam.root().size(), 4U);
    EXPECT_EQ(text(spam.root().raw()), "4:spam");

    // Any bytes, NUL and 0xff included.
    const std::string binary("5:a\0b\xff:", 7);
    const bencode::Document bytes = must_decode(binary);
    EXPECT_EQ(bytes.root().as_string(), std::string_view("a\0b\xff:", 5));

    // Leading zeros in the length: not canonical, written by some encoders.
    const bencode::Document padded = must_decode("003:abc");
    EXPECT_EQ(padded.root().as_string(), "abc");
    EXPECT_EQ(text(padded.root().raw()), "003:abc");

    const std::string long_string = "100000:" + std::string(100000, 'x');
    EXPECT_EQ(must_decode(long_string).root().size(), 100000U);
}

TEST(BencodeDecodeTest, BrokenStrings) {
    EXPECT_EQ(rejection("5:spam"), "invalid bencode at offset 0: string longer than the input");
    EXPECT_EQ(rejection("4spam"),
              "invalid bencode at offset 1: expected ':' after the string length");
    EXPECT_EQ(rejection("4"), "invalid bencode at offset 0: string longer than the input");
    EXPECT_EQ(rejection("1"), "invalid bencode at offset 1: unexpected end of input");
    EXPECT_EQ(rejection("10"), "invalid bencode at offset 0: string longer than the input");
    EXPECT_EQ(rejection("1:"), "invalid bencode at offset 0: string longer than the input");
    EXPECT_EQ(rejection("99999999999999999999999:x"),
              "invalid bencode at offset 0: string longer than the input");
    EXPECT_EQ(rejection("-1:x"), "invalid bencode at offset 0: unexpected byte 0x2d");
}

TEST(BencodeDecodeTest, Lists) {
    const bencode::Document doc = must_decode("l4:spami42eli1eel0:ee");
    const bencode::Node root = doc.root();
    ASSERT_TRUE(root.is_list());
    EXPECT_EQ(root.size(), 4U);
    EXPECT_EQ(root.at(0).as_string(), "spam");
    EXPECT_EQ(root.at(1).as_integer(), 42);
    EXPECT_EQ(root.at(2).at(0).as_integer(), 1);
    EXPECT_EQ(root.at(2).size(), 1U);
    EXPECT_EQ(root.at(3).at(0).as_string(), "");
    EXPECT_FALSE(root.at(4));
    EXPECT_EQ(text(root.at(2).raw()), "li1ee");
    EXPECT_EQ(text(root.at(3).raw()), "l0:e");

    std::vector<std::string> seen;
    for (const bencode::Node element : root.elements()) {
        seen.emplace_back(text(element.raw()));
    }
    EXPECT_EQ(seen, (std::vector<std::string>{"4:spam", "i42e", "li1ee", "l0:e"}));

    const bencode::Document empty = must_decode("le");
    EXPECT_TRUE(empty.root().is_list());
    EXPECT_EQ(empty.root().size(), 0U);
    EXPECT_TRUE(empty.root().elements().empty());
    EXPECT_FALSE(empty.root().at(0));
}

TEST(BencodeDecodeTest, Dictionaries) {
    const bencode::Document doc =
        must_decode("d3:bar4:spam3:fooi42e4:infod6:lengthi7e4:name1:xe4:listl1:a1:bee");
    const bencode::Node root = doc.root();
    ASSERT_TRUE(root.is_dict());
    EXPECT_EQ(root.size(), 4U);
    EXPECT_EQ(root.find("bar").as_string(), "spam");
    EXPECT_EQ(root.find("foo").as_integer(), 42);
    EXPECT_EQ(root.find("info").find("length").as_integer(), 7);
    EXPECT_EQ(text(root.find("info").raw()), "d6:lengthi7e4:name1:xe");
    EXPECT_EQ(root.find("list").at(1).as_string(), "b");
    EXPECT_FALSE(root.find("missing"));
    EXPECT_FALSE(root.find(""));
    EXPECT_FALSE(root.find("ba"));
    EXPECT_FALSE(root.find("barr"));

    std::vector<std::string> keys;
    for (const auto& [key, value] : root.items()) {
        keys.emplace_back(key);
        EXPECT_TRUE(value);
    }
    EXPECT_EQ(keys, (std::vector<std::string>{"bar", "foo", "info", "list"}));

    const bencode::Document empty = must_decode("de");
    EXPECT_TRUE(empty.root().is_dict());
    EXPECT_EQ(empty.root().size(), 0U);
    EXPECT_TRUE(empty.root().items().empty());
    EXPECT_FALSE(empty.root().find("a"));

    // Empty and binary keys.
    // The input outlives the Document: it holds no copy.
    const std::string binary_keys("d0:i1e2:\0\xffi2ee", 14);
    const bencode::Document odd = must_decode(binary_keys);
    EXPECT_EQ(odd.root().find("").as_integer(), 1);
    EXPECT_EQ(odd.root().find(std::string_view("\0\xff", 2)).as_integer(), 2);
}

TEST(BencodeDecodeTest, KeysInAnyOrderButNotRepeated) {
    const bencode::Document doc = must_decode("d1:bi2e1:ai1e1:ci3ee");
    EXPECT_EQ(doc.root().find("a").as_integer(), 1);
    EXPECT_EQ(doc.root().find("b").as_integer(), 2);
    EXPECT_EQ(doc.root().find("c").as_integer(), 3);
    std::string order;
    for (const auto& [key, value] : doc.root().items()) {
        order += key;
    }
    EXPECT_EQ(order, "bac"); // input order

    EXPECT_EQ(rejection("d1:ai1e1:ai2ee"), "invalid bencode at offset 7: repeated key");
    // Out of order first, the repeat found at the end of the dictionary.
    EXPECT_EQ(rejection("d1:bi1e1:ai2e1:bi3ee"), "invalid bencode at offset 13: repeated key");
    EXPECT_EQ(rejection("d1:cle1:bde1:ai0e1:cdee"), "invalid bencode at offset 17: repeated key");
    // Byte order, not signed char order: 0xff sorts after 'a'.
    must_decode("d1:ai1e1:\xffi2ee");
    // A prefix sorts first.
    must_decode("d1:ai1e2:aai2ee");
    // Repeats in nested dictionaries are independent of the outer one.
    must_decode("d1:ad1:ai1ee1:bd1:ai1eee");
}

TEST(BencodeDecodeTest, LargeUnsortedDictionary) {
    std::string input = "d";
    for (int i = 999; i >= 0; --i) {
        const std::string key = std::to_string(i);
        input += std::to_string(key.size()) + ":" + key + "i" + std::to_string(i) + "e";
    }
    input += "e";
    const bencode::Document doc = must_decode(input);
    EXPECT_EQ(doc.root().size(), 1000U);
    EXPECT_EQ(doc.root().find("500").as_integer(), 500);
    EXPECT_EQ(doc.root().find("0").as_integer(), 0);

    input.insert(input.size() - 1, "3:777i0e");
    EXPECT_EQ(rejection(input),
              "invalid bencode at offset " + std::to_string(input.size() - 9) + ": repeated key");
}

TEST(BencodeDecodeTest, BrokenStructure) {
    EXPECT_EQ(rejection(""), "invalid bencode at offset 0: empty input");
    EXPECT_EQ(rejection("l"), "invalid bencode at offset 1: unexpected end of input");
    EXPECT_EQ(rejection("li1e"), "invalid bencode at offset 4: unexpected end of input");
    EXPECT_EQ(rejection("d"), "invalid bencode at offset 1: unexpected end of input");
    EXPECT_EQ(rejection("d1:a"), "invalid bencode at offset 4: unexpected end of input");
    EXPECT_EQ(rejection("d1:ae"), "invalid bencode at offset 4: a key without a value");
    EXPECT_EQ(rejection("di1ei2ee"), "invalid bencode at offset 1: expected a string key or 'e'");
    EXPECT_EQ(rejection("dlei1ee"), "invalid bencode at offset 1: expected a string key or 'e'");
    EXPECT_EQ(rejection("e"), "invalid bencode at offset 0: unexpected byte 0x65");
    EXPECT_EQ(rejection("x"), "invalid bencode at offset 0: unexpected byte 0x78");
    EXPECT_EQ(rejection("lxe"), "invalid bencode at offset 1: unexpected byte 0x78");
    EXPECT_EQ(rejection("i1ei2e"), "invalid bencode at offset 3: data after the value");
    EXPECT_EQ(rejection("lee"), "invalid bencode at offset 2: data after the value");
    EXPECT_EQ(rejection("4:spam "), "invalid bencode at offset 6: data after the value");
}

TEST(BencodeDecodeTest, TrailingData) {
    const bencode::DecodeOptions options{.allow_trailing_data = true};
    const bencode::Document doc = must_decode("d8:msg_typei1e5:piecei0eeRAW METADATA", options);
    EXPECT_EQ(doc.root().find("piece").as_integer(), 0);
    EXPECT_EQ(text(doc.root().raw()), "d8:msg_typei1e5:piecei0ee");

    EXPECT_EQ(text(must_decode("i1ei2e", options).root().raw()), "i1e");
    EXPECT_EQ(text(must_decode("4:spameggs", options).root().raw()), "4:spam");
    EXPECT_EQ(text(must_decode("lee", options).root().raw()), "le");
    // Still one complete value first.
    EXPECT_EQ(rejection("li1e", options), "invalid bencode at offset 4: unexpected end of input");
}

TEST(BencodeDecodeTest, DepthLimit) {
    const auto nested = [](std::size_t levels) {
        return std::string(levels, 'l') + std::string(levels, 'e');
    };
    must_decode(nested(100));
    degitx::Result<bencode::Document> deep = bencode::decode(nested(101));
    ASSERT_FALSE(deep);
    EXPECT_EQ(deep.error().code(), Errc::limit_exceeded);
    EXPECT_EQ(deep.error().message(),
              "invalid bencode at offset 100: nested deeper than 100 levels");

    must_decode("i1e", {.max_depth = 0});
    must_decode("4:spam", {.max_depth = 0});
    EXPECT_FALSE(bencode::decode("le", {.max_depth = 0}));
    must_decode(nested(5000), {.max_depth = 5000});
}

TEST(BencodeDecodeTest, ValueAndSizeLimits) {
    must_decode("li1ei2ee", {.max_values = 3});
    degitx::Result<bencode::Document> many = bencode::decode("li1ei2ei3ee", {.max_values = 3});
    ASSERT_FALSE(many);
    EXPECT_EQ(many.error().code(), Errc::limit_exceeded);
    EXPECT_EQ(many.error().message(), "invalid bencode at offset 7: too many values");
    // Keys count.
    EXPECT_FALSE(bencode::decode("d1:ai1ee", {.max_values = 2}));
    must_decode("d1:ai1ee", {.max_values = 3});

    must_decode("4:spam", {.max_size = 6});
    degitx::Result<bencode::Document> big = bencode::decode("4:spam", {.max_size = 5});
    ASSERT_FALSE(big);
    EXPECT_EQ(big.error().code(), Errc::limit_exceeded);
    EXPECT_EQ(big.error().message(), "bencode input of 6 bytes exceeds the limit of 5 bytes");
}

TEST(BencodeDecodeTest, KrpcMessages) {
    // BEP 5 examples.
    const bencode::Document ping =
        must_decode("d1:ad2:id20:abcdefghij0123456789e1:q4:ping1:t2:aa1:y1:qe");
    const bencode::Node root = ping.root();
    EXPECT_EQ(root.find("y").get_string(), "q");
    EXPECT_EQ(root.find("q").get_string(), "ping");
    EXPECT_EQ(root.find("t").get_string(), "aa");
    EXPECT_EQ(root.find("a").find("id").get_string(), "abcdefghij0123456789");
    // Reading what is not there, or is of another kind, needs no checks along the way.
    EXPECT_EQ(root.find("r").find("nodes").get_string(), std::nullopt);
    EXPECT_EQ(root.find("t").find("x").get_string(), std::nullopt);
    EXPECT_EQ(root.find("a").find("id").find("x").get_integer(), std::nullopt);
    EXPECT_EQ(root.find("a").at(0).get_integer(), std::nullopt);
    EXPECT_TRUE(root.find("r").items().empty());
    EXPECT_TRUE(root.find("q").elements().empty());
    EXPECT_EQ(root.find("r").size(), 0U);
    EXPECT_TRUE(root.find("r").raw().empty());

    const bencode::Document values =
        must_decode("d1:rd2:id20:abcdefghij01234567895:token8:aoeusnth6:valuesl6:axje.u6:idhtnmee1:"
                    "t2:aa1:y1:re");
    std::vector<std::string> peers;
    for (const bencode::Node peer : values.root().find("r").find("values").elements()) {
        peers.emplace_back(peer.as_string());
    }
    EXPECT_EQ(peers, (std::vector<std::string>{"axje.u", "idhtnm"}));

    const bencode::Document error =
        must_decode("d1:eli201e23:A Generic Error Ocurrede1:t2:aa1:y1:ee");
    EXPECT_EQ(error.root().find("e").at(0).as_integer(), 201);
    EXPECT_EQ(error.root().find("e").at(1).as_string(), "A Generic Error Ocurred");
}

TEST(BencodeDecodeTest, EmptyNode) {
    const bencode::Node none;
    EXPECT_FALSE(none);
    EXPECT_FALSE(none.is_integer());
    EXPECT_FALSE(none.is_string());
    EXPECT_FALSE(none.is_list());
    EXPECT_FALSE(none.is_dict());
    EXPECT_EQ(none.get_integer(), std::nullopt);
    EXPECT_EQ(none.get_string(), std::nullopt);
    EXPECT_FALSE(none.find("a"));
    EXPECT_FALSE(none.at(0));
    EXPECT_EQ(none.size(), 0U);
    EXPECT_TRUE(none.raw().empty());
    EXPECT_TRUE(none.elements().empty());
    EXPECT_TRUE(none.items().empty());

    const bencode::Document doc;
    EXPECT_FALSE(doc.root());
}

TEST(BencodeDecodeTest, ReuseAndFailureEmptyTheDocument) {
    bencode::Document doc;
    ASSERT_TRUE(bencode::decode("li1ei2ee", doc));
    EXPECT_EQ(doc.root().size(), 2U);
    ASSERT_TRUE(bencode::decode("4:spam", doc));
    EXPECT_EQ(doc.root().as_string(), "spam");
    EXPECT_FALSE(bencode::decode("l", doc));
    EXPECT_FALSE(doc.root());
    ASSERT_TRUE(bencode::decode("de", doc));
    EXPECT_TRUE(doc.root().is_dict());
}

TEST(BencodeDecodeTest, ByteInputsAndNodesSurviveAMove) {
    const std::vector<std::uint8_t> packet = {'l', '1', ':', 'x', 'e'};
    degitx::Result<bencode::Document> doc = bencode::decode(std::span(packet));
    ASSERT_TRUE(doc);
    const bencode::Node first = doc->root().at(0);
    const bencode::Document moved = std::move(*doc);
    EXPECT_EQ(first.as_string(), "x");
    EXPECT_EQ(moved.root().at(0).as_string(), "x");

    const std::vector<std::byte> bytes(std::as_bytes(std::span(packet)).begin(),
                                       std::as_bytes(std::span(packet)).end());
    bencode::Document reused;
    ASSERT_TRUE(bencode::decode(std::span<const std::byte>(bytes), reused));
    EXPECT_EQ(reused.root().size(), 1U);
}

TEST(BencodeDecodeTest, ArenaAllocator) {
    degitx::MonotonicArena arena;
    degitx::Result<bencode::Document> doc = bencode::decode("d1:al1:b1:cee", {}, &arena);
    ASSERT_TRUE(doc);
    EXPECT_EQ(doc->get_allocator().resource(), &arena);
    EXPECT_EQ(doc->root().find("a").at(1).as_string(), "c");
}

TEST(BencodeDecodeTest, AccessorsOfTheWrongKindAbort) {
    const bencode::Document doc = must_decode("li1e1:xe");
    EXPECT_DEATH_IF_SUPPORTED(static_cast<void>(doc.root().as_integer()),
                              "expected an integer, the node is a list");
    EXPECT_DEATH_IF_SUPPORTED(static_cast<void>(doc.root().at(0).as_string()),
                              "expected a string, the node is an integer");
    EXPECT_DEATH_IF_SUPPORTED(static_cast<void>(doc.root().at(5).as_string()),
                              "expected a string, the node is empty");
}

} // namespace
