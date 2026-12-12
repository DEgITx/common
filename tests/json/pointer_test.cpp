#include <degitx/json/parse.hpp>
#include <degitx/json/pointer.hpp>

#include <gtest/gtest.h>

#include <string_view>

namespace degitx::json {
namespace {

// The example document of RFC 6901, section 5.
constexpr std::string_view kDocument = R"({
    "foo": ["bar", "baz"],
    "": 0,
    "a/b": 1,
    "c%d": 2,
    "e^f": 3,
    "g|h": 4,
    "i\\j": 5,
    "k\"l": 6,
    " ": 7,
    "m~n": 8
})";

TEST(JsonPointerTest, Rfc6901Examples) {
    Result<Value> doc = parse(kDocument);
    ASSERT_TRUE(doc);
    EXPECT_EQ(find_pointer(*doc, ""), &*doc);
    EXPECT_EQ(*find_pointer(*doc, "/foo"), array({"bar", "baz"}));
    EXPECT_EQ(*find_pointer(*doc, "/foo/0"), Value("bar"));
    EXPECT_EQ(*find_pointer(*doc, "/"), Value(0));
    EXPECT_EQ(*find_pointer(*doc, "/a~1b"), Value(1));
    EXPECT_EQ(*find_pointer(*doc, "/c%d"), Value(2));
    EXPECT_EQ(*find_pointer(*doc, "/e^f"), Value(3));
    EXPECT_EQ(*find_pointer(*doc, "/g|h"), Value(4));
    EXPECT_EQ(*find_pointer(*doc, "/i\\j"), Value(5));
    EXPECT_EQ(*find_pointer(*doc, "/k\"l"), Value(6));
    EXPECT_EQ(*find_pointer(*doc, "/ "), Value(7));
    EXPECT_EQ(*find_pointer(*doc, "/m~0n"), Value(8));
}

TEST(JsonPointerTest, MissingAndMalformed) {
    Result<Value> doc = parse(R"({"a":[{"b":1},2],"~1":3})");
    ASSERT_TRUE(doc);
    EXPECT_EQ(*find_pointer(*doc, "/a/0/b"), Value(1));
    EXPECT_EQ(*find_pointer(*doc, "/~01"), Value(3)); // "~0" then "1": the key "~1"
    EXPECT_EQ(find_pointer(*doc, "/a/2"), nullptr);   // out of range
    EXPECT_EQ(find_pointer(*doc, "/a/01"), nullptr);  // leading zero
    EXPECT_EQ(find_pointer(*doc, "/a/-"), nullptr);   // "-" is past the end
    EXPECT_EQ(find_pointer(*doc, "/a/+1"), nullptr);
    EXPECT_EQ(find_pointer(*doc, "/a/0/b/c"), nullptr); // into a scalar
    EXPECT_EQ(find_pointer(*doc, "/x"), nullptr);
    EXPECT_EQ(find_pointer(*doc, "a"), nullptr);   // must start with '/'
    EXPECT_EQ(find_pointer(*doc, "/~2"), nullptr); // bad escape

    Value& mutable_doc = *doc;
    *find_pointer(mutable_doc, "/a/1") = "changed";
    EXPECT_EQ((*doc)["a"][1], Value("changed"));

    EXPECT_TRUE(validate_pointer(""));
    EXPECT_TRUE(validate_pointer("/a/~0~1/0"));
    const Status bad = validate_pointer("a/b");
    ASSERT_FALSE(bad);
    EXPECT_EQ(bad.error().code(), Errc::invalid_argument);
    EXPECT_EQ(validate_pointer("/a~").error().message(),
              "JSON pointer \"/a~\": '~' at offset 2 must be followed by 0 or 1");
}

} // namespace
} // namespace degitx::json
