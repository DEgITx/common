#include <degitx/core/arena.hpp>
#include <degitx/json/parse.hpp>
#include <degitx/json/value.hpp>
#include <degitx/json/writer.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <format>
#include <iterator>
#include <limits>
#include <memory_resource>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace degitx::json {
namespace {

static_assert(sizeof(Value) == 16); // resource and kind in one word, then the payload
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
    EXPECT_DEATH_IF_SUPPORTED(static_cast<void>(number.as_string()),
                              "json::Value is int64, not string");
    EXPECT_DEATH_IF_SUPPORTED(number["key"], "json::Value is int64, not object");
    EXPECT_DEATH_IF_SUPPORTED(number.push_back(1), "json::Value is int64, not array");
    Value growable = array({1});
    EXPECT_DEATH_IF_SUPPORTED(static_cast<void>(growable[-1]), "index -1 is negative");
    Value text("x");
    EXPECT_DEATH_IF_SUPPORTED(text["key"],
                              "json::Value is string, not object"); // only null is retyped
    EXPECT_DEATH_IF_SUPPORTED(text[0], "json::Value is string, not array");
    EXPECT_DEATH_IF_SUPPORTED(static_cast<void>(text.as<int>()),
                              "json::Value \\(string\\) does not hold the requested type");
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

TEST(JsonValueTest, TypedGet) {
    const Value small(200);
    EXPECT_EQ(small.get<int>(), 200);
    EXPECT_EQ(small.get<std::uint8_t>(), 200);
    EXPECT_EQ(small.get<std::int8_t>(), std::nullopt); // out of range, not wrapped
    EXPECT_EQ(small.get<double>(), 200.0);
    EXPECT_EQ(small.get<float>(), 200.0F);
    EXPECT_EQ(small.get<bool>(), std::nullopt);
    EXPECT_EQ(small.get<std::string_view>(), std::nullopt);
    EXPECT_EQ(Value(-1).get<unsigned>(), std::nullopt);
    EXPECT_EQ(Value(-1).get<std::int64_t>(), -1);
    EXPECT_EQ(Value(std::numeric_limits<std::uint64_t>::max()).get<std::uint64_t>(),
              std::numeric_limits<std::uint64_t>::max());
    EXPECT_EQ(Value(std::numeric_limits<std::uint64_t>::max()).get<std::int64_t>(), std::nullopt);
    EXPECT_EQ(Value(2.0).get<int>(), std::nullopt); // doubles are never truncated
    EXPECT_EQ(Value(true).get<bool>(), true);
    EXPECT_EQ(Value("text").get<std::string_view>(), "text");
    EXPECT_EQ(Value("text").get<std::string>(), std::string("text"));
}

TEST(JsonValueTest, TotalLookupChains) {
    const Value doc = parsed(R"({"items":[{"title":"first","n":1}],"port":8080,"name":"x"})");
    EXPECT_EQ(doc.get("items").get(0).get("title").get<std::string_view>(), "first");
    EXPECT_EQ(doc.get("items").get(0).get("n").get<int>(), 1);
    // Every missing step yields null instead of failing.
    EXPECT_TRUE(doc.get("missing").get(3).get("x").is_null());
    EXPECT_TRUE(doc.get("items").get(1).is_null());
    EXPECT_TRUE(doc.get("items").get(-1).is_null());
    EXPECT_TRUE(doc.get("port").get("x").is_null()); // a number has no members
    EXPECT_TRUE(doc.get("items").get("title").is_null());
    EXPECT_TRUE(doc.contains("port"));
    EXPECT_FALSE(doc.contains("host"));
    EXPECT_FALSE(Value(1).contains("port"));

    EXPECT_EQ(doc.value("port", 80), 8080);
    EXPECT_EQ(doc.value("timeout", 30), 30);
    EXPECT_EQ(doc.value("name", 0), 0);              // present but not an integer
    EXPECT_EQ(doc.value("port", std::int8_t{5}), 5); // does not fit
    EXPECT_EQ(doc.value("name", "default"), "x");
    EXPECT_EQ(doc.value("host", "localhost"), "localhost");
    EXPECT_EQ(doc.value("name", std::string("s")), "x");
    EXPECT_EQ(doc.value("ratio", 0.5), 0.5);
    EXPECT_EQ(doc.value("port", 0.5), 8080.0);
    EXPECT_EQ(doc.value("debug", false), false);
}

TEST(JsonValueTest, IndexingWithAnyIntegerType) {
    Value list = array({10, 20, 30});
    const int i = 1;
    const std::size_t u = 2;
    EXPECT_EQ(list[i], Value(20));
    EXPECT_EQ(list[u], Value(30));
    list[0] = "first";
    EXPECT_EQ(std::as_const(list)[0], Value("first"));
}

TEST(JsonValueTest, BuildStepByStepLikeNlohmann) {
    Value doc;
    doc["user"]["name"] = "x";           // null -> object, twice
    doc["user"]["roles"].push_back("a"); // null -> array
    doc["matrix"][1][2] = 5;             // null -> array, grown with nulls
    doc["count"] = 3;
    EXPECT_EQ(doc, parsed(R"({"user":{"name":"x","roles":["a"]},"matrix":[null,[null,null,5]],)"
                          R"("count":3})"));
    EXPECT_TRUE(doc.erase("count"));
    EXPECT_FALSE(doc.erase("count"));
    EXPECT_FALSE(Value(1).erase("count"));
    EXPECT_EQ(doc.size(), 2U);
}

TEST(JsonValueTest, Literals) {
    const Value reply = {{"id", 7}, {"tags", {"a", "b"}}, {"nested", {{"ok", true}}}};
    EXPECT_EQ(reply, parsed(R"({"id":7,"tags":["a","b"],"nested":{"ok":true}})"));
    const Value list = {1, "two", nullptr, 2.5};
    EXPECT_EQ(list, parsed(R"([1,"two",null,2.5])"));
    const Value pair = {"a", 1}; // not a list of pairs: an array
    EXPECT_EQ(pair, parsed(R"(["a",1])"));
    const Value pairs = {{"a", 1}}; // a list of pairs: an object
    EXPECT_EQ(pairs, parsed(R"({"a":1})"));
    EXPECT_EQ(array({Value{"a", 1}}), parsed(R"([["a",1]])")); // explicit when that is meant
    const Value empty = {};
    EXPECT_TRUE(empty.is_null());
    const Value one{5}; // braces mean a list
    EXPECT_EQ(one, parsed("[5]"));

    MonotonicArena arena;
    const Value in_arena({{"key", "a string longer than the small-string buffer"}}, &arena);
    EXPECT_EQ(in_arena["key"].as_string().get_allocator().resource(), &arena);
}

TEST(JsonValueTest, IterationWithStructuredBindings) {
    Value doc = parsed(R"({"a":1,"b":[10,20],"c":"x"})");
    std::vector<std::string> keys;
    for (const auto& [key, value] : doc.items()) {
        keys.emplace_back(key);
        static_cast<void>(value);
    }
    EXPECT_EQ(keys, (std::vector<std::string>{"a", "b", "c"}));
    for (auto& [key, value] : doc.items()) { // values are mutable, keys stay const
        static_assert(std::is_const_v<std::remove_reference_t<decltype(key)>>);
        if (key == "a") {
            value = 2;
        }
    }
    EXPECT_EQ(doc["a"], Value(2));
    for (const auto& [key, value] : doc.as_object()) {
        EXPECT_FALSE(key.empty());
        static_cast<void>(value);
    }
    std::int64_t sum = 0;
    for (const Value& element : doc.get("b").elements()) {
        sum += element.as<std::int64_t>();
    }
    EXPECT_EQ(sum, 30);
    // Other kinds iterate as empty ranges.
    EXPECT_TRUE(doc.get("c").items().empty());
    EXPECT_TRUE(doc.get("missing").elements().empty());
}

TEST(JsonValueTest, ConstIndexingNeverFails) {
    const Value doc = parsed(R"({"a":{"b":[1,2]},"s":"x"})");
    EXPECT_EQ(doc["a"]["b"][1], Value(2));
    EXPECT_TRUE(doc["a"]["b"][5].is_null());
    EXPECT_TRUE(doc["a"]["b"][-1].is_null());
    EXPECT_TRUE(doc["missing"]["x"][0].is_null());
    EXPECT_TRUE(doc["s"]["x"].is_null());
    EXPECT_EQ(doc.size(), 2U); // reading added nothing
}

TEST(JsonValueTest, CheckedAs) {
    const Value doc = parsed(R"({"n":5,"s":"x","f":1.5,"b":true})");
    EXPECT_EQ(doc["n"].as<int>(), 5);
    EXPECT_EQ(doc["s"].as<std::string>(), "x");
    EXPECT_EQ(doc["f"].as<double>(), 1.5);
    EXPECT_TRUE(doc["b"].as<bool>());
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

TEST(JsonObjectTest, IndexFollowsEveryChange) {
    // An object past the index threshold, changed every way an Object can be, keeps answering
    // lookups like a plain list of members would. Keys of up to 38 bytes: stored in place and
    // allocated.
    const auto name = [](int i) {
        return std::format("key {} {}", i, std::string(static_cast<std::size_t>(i % 30), 'x'));
    };
    Object object;
    std::vector<std::pair<std::string, int>> expected;
    const auto check = [&](const Object& checked) {
        ASSERT_EQ(checked.size(), expected.size());
        std::size_t position = 0;
        for (const Member& member : checked) {
            EXPECT_EQ(std::string_view(member.key()), expected[position].first);
            EXPECT_EQ(member.value().as_int64(), expected[position].second);
            ++position;
        }
        for (const auto& [key, number] : expected) {
            const Value* value = checked.find(key);
            ASSERT_NE(value, nullptr) << key;
            EXPECT_EQ(value->as_int64(), number) << key;
        }
        EXPECT_EQ(checked.find("absent"), nullptr);
    };
    for (int i = 0; i < 100; ++i) {
        object[name(i)] = i;
        expected.emplace_back(name(i), i);
    }
    check(object);
    // Erasing from the middle shifts every later position.
    for (int i = 10; i < 60; i += 3) {
        ASSERT_TRUE(object.erase(name(i)));
        std::erase_if(expected, [&](const auto& entry) { return entry.first == name(i); });
    }
    check(object);
    // Re-inserting appends; replacing keeps the position.
    object.insert(name(10), -10);
    expected.emplace_back(name(10), -10);
    object.insert_or_assign(name(0), -1);
    expected.front().second = -1;
    EXPECT_FALSE(object.insert(name(1), 5).second);
    check(object);

    MonotonicArena arena;
    const Object copied(object, &arena);
    check(copied);
    Object moved_across(Object(object), &arena); // another resource: copied member by member
    check(moved_across);
    Object moved(std::move(moved_across)); // same resource: storage and index move
    check(moved);
    Object assigned;
    assigned = moved;
    check(assigned);
    assigned = std::move(moved);
    check(assigned);

    object.clear();
    expected.clear();
    check(object);
    for (int i = 0; i < 40; ++i) {
        object[std::to_string(i)] = i;
        expected.emplace_back(std::to_string(i), i);
    }
    check(object);
}

TEST(JsonObjectTest, EmptyKeys) {
    Object object;
    object[std::string_view{}] = 1; // a view with a null data()
    EXPECT_EQ(object.find("")->as_int64(), 1);
    EXPECT_EQ(parse(R"({"":2})")->get("").as_int64(), 2);
}

TEST(JsonObjectTest, KeysOfEveryLength) {
    // Keys are compared in 4- and 8-byte pieces: keys that differ in one byte, at every position
    // and every length, must stay apart, below and above the index threshold.
    for (const std::size_t members : {std::size_t{8}, std::size_t{40}}) {
        Object object;
        std::vector<std::string> keys;
        for (std::size_t size = 0; size <= 24; ++size) {
            for (std::size_t at = 0; at < (std::max)(size, std::size_t{1}); ++at) {
                std::string key(size, 'k');
                if (size != 0) {
                    key[at] = 'x';
                }
                if (std::ranges::find(keys, key) == keys.end()) {
                    keys.push_back(key);
                }
            }
        }
        for (std::size_t first = 0; first < keys.size(); first += members) {
            object.clear();
            const std::size_t last = (std::min)(keys.size(), first + members);
            for (std::size_t i = first; i < last; ++i) {
                object[keys[i]] = static_cast<std::int64_t>(i);
            }
            for (std::size_t i = 0; i < keys.size(); ++i) {
                const Value* value = object.find(keys[i]);
                if (i >= first && i < last) {
                    ASSERT_NE(value, nullptr) << keys[i];
                    EXPECT_EQ(value->as_int64(), static_cast<std::int64_t>(i));
                } else {
                    EXPECT_EQ(value, nullptr) << keys[i];
                }
            }
        }
    }
}

TEST(JsonValueTest, EveryKindKeepsItsResource) {
    // The resource and the kind share a word: each must come back intact.
    MonotonicArena arena;
    const auto expect = [&arena](const Value& value, Kind kind) {
        EXPECT_EQ(value.kind(), kind);
        EXPECT_EQ(value.get_allocator().resource(), &arena);
    };
    expect(Value(&arena), Kind::null);
    expect(Value(true, &arena), Kind::boolean);
    expect(Value(-7, &arena), Kind::int64);
    expect(Value(std::numeric_limits<std::uint64_t>::max(), &arena), Kind::uint64);
    expect(Value(2.5, &arena), Kind::float64);
    expect(Value("a string longer than any small-string buffer", &arena), Kind::string);
    expect(Value(Array(&arena), &arena), Kind::array);
    expect(Value(Object(&arena), &arena), Kind::object);
    EXPECT_EQ(Value(-7, &arena).as_int64(), -7);
    EXPECT_EQ(Value(std::numeric_limits<std::uint64_t>::max(), &arena).as_uint64(),
              std::numeric_limits<std::uint64_t>::max());

    // Moving within a resource steals; across resources it copies; the target keeps its own.
    Value target(&arena);
    target = Value("moved in from the default resource, long enough to allocate");
    EXPECT_EQ(target.get_allocator().resource(), &arena);
    EXPECT_EQ(target.as_string().get_allocator().resource(), &arena);
    Value same(&arena);
    same = std::move(target);
    EXPECT_EQ(same.as_string(), "moved in from the default resource, long enough to allocate");
    Value& alias = same;
    same = std::move(alias); // self-assignment keeps the value
    EXPECT_EQ(same.as_string(), "moved in from the default resource, long enough to allocate");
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

TEST(JsonParseTest, DuplicateKeysInLargeObjects) {
    // Past the index threshold duplicates are found through the index; inner objects of the
    // same size have indexes of their own while the outer one is open.
    std::string members;
    for (int i = 0; i < 30; ++i) {
        members += std::format(R"("k{}":{{"i{}":{},"j":[{}]}},)", i, i, i, i);
    }
    std::string inner;
    for (int i = 0; i < 20; ++i) {
        inner += std::format(R"("n{}":{},)", i, i);
    }
    inner.pop_back();
    const std::string text = "{" + members + R"("big":{)" + inner + R"(},"k7":0})";
    Result<Value> result = parse(text);
    ASSERT_FALSE(result);
    EXPECT_EQ(result.error().message(),
              std::format("invalid JSON at line 1, column {}: duplicate key \"k7\"",
                          text.rfind(R"("k7")") + 1));

    ParseOptions options;
    options.duplicate_keys = DuplicateKeys::keep_first;
    result = parse(text, options);
    ASSERT_TRUE(result);
    EXPECT_EQ(result->size(), 31U);
    EXPECT_EQ((*result)["k7"]["i7"].as_int64(), 7);
    EXPECT_EQ((*result)["big"]["n19"].as_int64(), 19);

    options.duplicate_keys = DuplicateKeys::keep_last;
    result = parse(text, options);
    ASSERT_TRUE(result);
    EXPECT_EQ(result->size(), 31U);
    EXPECT_EQ((*result)["k7"].as_int64(), 0);
    EXPECT_EQ(std::next(result->as_object().begin(), 7)->key(), "k7"); // its first position

    // Lookups and changes work on the parsed index.
    Object& object = result->as_object();
    for (int i = 0; i < 30; ++i) {
        EXPECT_NE(object.find(std::format("k{}", i)), nullptr) << i;
    }
    EXPECT_TRUE(object.erase("k0"));
    object["new"] = 1;
    EXPECT_EQ(object.find("k0"), nullptr);
    EXPECT_EQ(object.find("k29")->get("i29").as_int64(), 29);
    EXPECT_EQ(object.find("new")->as_int64(), 1);

    // A duplicate inside a large object nested in another one, while both are open, fails
    // cleanly (the open indexes are released; debug builds check that).
    const std::string nested = "{" + members + R"("big":{)" + inner + R"(,"n3":1}})";
    result = parse(nested);
    ASSERT_FALSE(result);
    EXPECT_NE(result.error().message().find("duplicate key \"n3\""), std::string::npos);
    MonotonicArena arena;
    EXPECT_FALSE(parse(nested, {}, &arena));
}

TEST(JsonParseTest, DeepAndWideDocuments) {
    // Deeper and wider than the parser's inline stacks: every container must come out whole.
    ParseOptions options;
    options.max_depth = 2000;
    std::string deep;
    for (int i = 0; i < 600; ++i) {
        deep += i % 2 == 0 ? R"({"a":[1,)" : "[";
    }
    deep += "null";
    for (int i = 599; i >= 0; --i) {
        deep += i % 2 == 0 ? "]}" : "]";
    }
    Result<Value> doc = parse(deep, options);
    ASSERT_TRUE(doc) << doc.error().message();
    EXPECT_EQ(write(*doc), deep);

    std::string wide = "[";
    for (int i = 0; i < 200; ++i) {
        wide += std::format(R"({{"id":{},"list":[{},{},{}],"o":{{"x":"{}"}}}},)", i, i, i + 1,
                            i + 2, std::string(static_cast<std::size_t>(i % 40), 'v'));
    }
    wide.back() = ']';
    doc = parse(wide);
    ASSERT_TRUE(doc);
    EXPECT_EQ(write(*doc), wide);
    EXPECT_EQ((*doc)[199]["list"][2].as_int64(), 201);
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
