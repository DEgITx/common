#include <degitx/core/arena.hpp>
#include <degitx/json/parse.hpp>
#include <degitx/json/value.hpp>

#include <gtest/gtest.h>

#include <cstdint>
#include <limits>
#include <memory_resource>
#include <string>
#include <type_traits>
#include <vector>

namespace degitx::json {
namespace {

static_assert(sizeof(Value) == 24);
static_assert(std::is_nothrow_move_constructible_v<Value>);
static_assert(std::is_nothrow_move_constructible_v<Member>);
// No accidental conversions: characters and arbitrary pointers are not values.
static_assert(!std::is_constructible_v<Value, char>);
static_assert(!std::is_constructible_v<Value, const int*>);
static_assert(std::uses_allocator_v<Value, std::pmr::polymorphic_allocator<Value>>);

Value parsed(std::string_view text) {
    Result<Value> result = parse(text);
    EXPECT_TRUE(result) << text << ": " << result.error().message();
    return result ? std::move(*result) : Value{};
}

TEST(JsonValueTest, KindsAndAccessors) {
    EXPECT_TRUE(Value().is_null());
    EXPECT_TRUE(Value(nullptr).is_null());
    EXPECT_EQ(Value(true).get_bool(), true);
    EXPECT_EQ(Value(-5).kind(), Kind::int64);
    EXPECT_EQ(Value(5U).kind(), Kind::int64); // unsigned values that fit are int64
    EXPECT_EQ(Value(std::numeric_limits<std::uint64_t>::max()).kind(), Kind::uint64);
    EXPECT_EQ(Value(1.5).kind(), Kind::float64);
    EXPECT_EQ(Value(1.5F).get_double(), 1.5);
    EXPECT_EQ(Value("text").get_string(), "text");
    EXPECT_EQ(Value(std::string("s")).get_string(), "s");
    EXPECT_EQ(Value(std::string_view("v")).as_string(), "v");

    const Value number(42);
    EXPECT_EQ(number.get_int64(), 42);
    EXPECT_EQ(number.get_uint64(), 42U);
    EXPECT_EQ(number.get_double(), 42.0);
    EXPECT_EQ(number.get_bool(), std::nullopt);
    EXPECT_EQ(number.get_string(), std::nullopt);
    EXPECT_EQ(number.get_array(), nullptr);
    EXPECT_EQ(number.get_object(), nullptr);
    EXPECT_EQ(number.find("x"), nullptr);
    EXPECT_EQ(number.size(), 0U);

    EXPECT_EQ(Value(-1).get_uint64(), std::nullopt);
    const Value big(std::numeric_limits<std::uint64_t>::max());
    EXPECT_EQ(big.get_int64(), std::nullopt);
    EXPECT_EQ(big.as_uint64(), std::numeric_limits<std::uint64_t>::max());
    EXPECT_EQ(Value(2.5).get_int64(), std::nullopt); // doubles are not truncated
}

TEST(JsonValueDeathTest, CheckedAccessorsAndMutators) {
    Value number(1);
    EXPECT_DEATH(static_cast<void>(number.as_string()), "json::Value is int64, not string");
    EXPECT_DEATH(number["key"], "json::Value is int64, not object");
    EXPECT_DEATH(number.push_back(1), "json::Value is int64, not array");
    Value list = array({1});
    EXPECT_DEATH(static_cast<void>(list[1]), "index 1 out of range");
    Value null;
    EXPECT_DEATH(null["key"], "json::Value is null, not object"); // no silent retyping
}

TEST(JsonValueTest, BuildAndModify) {
    Value doc = object({{"id", 7}, {"name", "x"}, {"tags", array({"a", "b"})}});
    doc["ok"] = true;
    doc["id"] = 8; // existing member, same position
    doc.find("tags")->push_back("c");
    EXPECT_EQ(doc.size(), 4U);
    EXPECT_EQ(doc.find("id")->as_int64(), 8);
    EXPECT_EQ(doc["tags"].size(), 3U);
    EXPECT_EQ(doc["tags"][2].as_string(), "c");

    std::vector<std::string> keys;
    for (const Member& member : doc.as_object()) {
        keys.emplace_back(member.key());
    }
    EXPECT_EQ(keys, (std::vector<std::string>{"id", "name", "tags", "ok"}));

    // Builders: a repeated key keeps the last value.
    EXPECT_EQ(object({{"a", 1}, {"a", 2}}), object({{"a", 2}}));
    EXPECT_EQ(array().size(), 0U);
    EXPECT_TRUE(object().is_object());
}

TEST(JsonObjectTest, InsertEraseAndOrder) {
    Object object;
    EXPECT_TRUE(object.insert("a", 1).second);
    EXPECT_FALSE(object.insert("a", 2).second); // keeps the first
    EXPECT_EQ(object.find("a")->as_int64(), 1);
    object.insert_or_assign("b", 2);
    object.insert_or_assign("a", 3);
    object["c"] = 4;
    EXPECT_TRUE(object.erase("b"));
    EXPECT_FALSE(object.erase("b"));
    ASSERT_EQ(object.size(), 2U);
    EXPECT_EQ(object.begin()->key(), "a");
    EXPECT_EQ(object.begin()->value().as_int64(), 3);
    EXPECT_EQ((object.begin() + 1)->key(), "c");
    EXPECT_FALSE(object.contains("b"));
}

TEST(JsonObjectTest, LargeObjectsUseTheIndex) {
    Object object;
    for (int i = 0; i < 1000; ++i) {
        object.insert(std::to_string(i), i);
    }
    for (int i = 0; i < 1000; ++i) {
        const Value* value = object.find(std::to_string(i));
        ASSERT_NE(value, nullptr) << i;
        EXPECT_EQ(value->as_int64(), i);
    }
    EXPECT_EQ(object.find("1000"), nullptr);
    // Erase all but the last 10 (crossing back below the threshold), checking lookups.
    for (int i = 0; i < 990; ++i) {
        ASSERT_TRUE(object.erase(std::to_string(i)));
    }
    EXPECT_EQ(object.size(), 10U);
    for (int i = 990; i < 1000; ++i) {
        EXPECT_EQ(object.find(std::to_string(i))->as_int64(), i);
    }
    EXPECT_EQ(object.find("5"), nullptr);
    Object copy = object;
    EXPECT_EQ(copy, object);
}

TEST(JsonValueTest, Equality) {
    EXPECT_EQ(parsed(R"({"a":1,"b":[1,2]})"), parsed(R"({"b":[1,2],"a":1})"));
    EXPECT_NE(parsed("[1,2]"), parsed("[2,1]"));
    EXPECT_EQ(Value(1), Value(1.0));
    EXPECT_EQ(Value(1.0), Value(1));
    EXPECT_NE(Value(1), Value(1.5));
    EXPECT_NE(Value(1), Value(true));
    EXPECT_NE(Value(0), Value(nullptr));
    EXPECT_EQ(Value(std::numeric_limits<std::uint64_t>::max()),
              Value(std::numeric_limits<std::uint64_t>::max()));
    EXPECT_NE(Value(std::numeric_limits<std::uint64_t>::max()), Value(-1));
    EXPECT_EQ(Value(std::uint64_t{1} << 63U), Value(0x1p63));
    EXPECT_NE(Value(std::numeric_limits<std::int64_t>::max()), Value(0x1p63));
    EXPECT_NE(parsed(R"({"a":1})"), parsed(R"({"a":1,"b":2})"));
    EXPECT_NE(parsed(R"({"a":1})"), parsed(R"({"b":1})"));
}

TEST(JsonValueTest, CopyMoveAndSelfReferences) {
    Value doc = parsed(R"({"child":{"x":[1,2,3]},"n":1})");
    const Value copy = doc;
    EXPECT_EQ(copy, doc);

    Value moved = std::move(doc);
    EXPECT_TRUE(doc.is_null()); // NOLINT(bugprone-use-after-move): the moved-from state is null
    EXPECT_EQ(moved, copy);

    // Assigning a descendant to its ancestor.
    moved = moved["child"];
    EXPECT_EQ(moved, parsed(R"({"x":[1,2,3]})"));
    moved = std::move(moved["x"]);
    EXPECT_EQ(moved, parsed("[1,2,3]"));
    EXPECT_EQ(moved.size(), 3U);
}

TEST(JsonValueTest, ParseIntoAnArena) {
    MonotonicArena arena;
    // Nothing may come from the default resource while parsing into the arena.
    std::pmr::memory_resource* previous =
        std::pmr::set_default_resource(std::pmr::null_memory_resource());
    Result<Value> doc =
        parse(R"({"a":[1,"long string, not small-string optimized"],"b":{"c":2}})", {}, &arena);
    std::pmr::set_default_resource(previous);
    ASSERT_TRUE(doc);
    EXPECT_EQ(doc->get_allocator().resource(), &arena);
    EXPECT_EQ((*doc)["a"].get_allocator().resource(), &arena);
    EXPECT_EQ((*doc)["a"][1].as_string().get_allocator().resource(), &arena);
    EXPECT_EQ((*doc)["b"].as_object().get_allocator().resource(), &arena);

    // A copy without an allocator goes to the default resource; equality ignores allocators.
    const Value copy = *doc;
    EXPECT_EQ(copy.get_allocator().resource(), std::pmr::get_default_resource());
    EXPECT_EQ(copy, *doc);
    // Moving into an arena-allocated array copies into the arena.
    Value element(std::string(100, 'x'));
    (*doc)["a"].push_back(std::move(element));
    EXPECT_EQ((*doc)["a"][2].as_string().get_allocator().resource(), &arena);
}

TEST(JsonParseTest, DuplicateKeys) {
    const std::string_view text = R"({"a": 1, "b": {"x": 1, "x": 2}, "a": [3]})";
    Result<Value> result = parse(text);
    ASSERT_FALSE(result);
    EXPECT_EQ(result.error().code(), Errc::parse_error);
    EXPECT_EQ(result.error().message(), "invalid JSON at line 1, column 24: duplicate key \"x\"");

    ParseOptions options;
    options.duplicate_keys = DuplicateKeys::keep_first;
    result = parse(text, options);
    ASSERT_TRUE(result);
    EXPECT_EQ(*result, parsed(R"({"a": 1, "b": {"x": 1}})"));

    options.duplicate_keys = DuplicateKeys::keep_last;
    result = parse(text, options);
    ASSERT_TRUE(result);
    EXPECT_EQ(*result, parsed(R"({"a": [3], "b": {"x": 2}})"));
    EXPECT_EQ(result->as_object().begin()->key(), "a"); // the first position is kept

    // A dropped duplicate may itself contain duplicates and nested containers.
    options.duplicate_keys = DuplicateKeys::keep_first;
    result = parse(R"({"a": 1, "a": {"y": [1, {"z": 1, "z": 2}], "y": 2}, "c": 3})", options);
    ASSERT_TRUE(result);
    EXPECT_EQ(*result, parsed(R"({"a": 1, "c": 3})"));
}

TEST(JsonParseTest, ScalarsAndErrorsPropagate) {
    EXPECT_EQ(parsed("\"top\""), Value("top"));
    EXPECT_EQ(parsed("-12"), Value(-12));
    Result<Value> result = parse("[1,");
    ASSERT_FALSE(result);
    EXPECT_EQ(result.error().message(), "invalid JSON at line 1, column 4: expected a value");
    ParseOptions options = ParseOptions::jsonc();
    EXPECT_TRUE(parse("[1,] // ok", options));
}

} // namespace
} // namespace degitx::json
