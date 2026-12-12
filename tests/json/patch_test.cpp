#include <degitx/core/arena.hpp>
#include <degitx/json/parse.hpp>
#include <degitx/json/patch.hpp>

#include <gtest/gtest.h>

#include <array>
#include <string_view>

namespace degitx::json {
namespace {

Value parsed(std::string_view text) {
    Result<Value> result = parse(text);
    EXPECT_TRUE(result) << text;
    return result ? std::move(*result) : Value{};
}

struct PatchCase {
    std::string_view target;
    std::string_view patch;
    std::string_view result;
};

// RFC 7396, appendix A.
constexpr std::array kRfcExamples = {
    PatchCase{R"({"a":"b"})", R"({"a":"c"})", R"({"a":"c"})"},
    PatchCase{R"({"a":"b"})", R"({"b":"c"})", R"({"a":"b","b":"c"})"},
    PatchCase{R"({"a":"b"})", R"({"a":null})", R"({})"},
    PatchCase{R"({"a":"b","b":"c"})", R"({"a":null})", R"({"b":"c"})"},
    PatchCase{R"({"a":["b"]})", R"({"a":"c"})", R"({"a":"c"})"},
    PatchCase{R"({"a":"c"})", R"({"a":["b"]})", R"({"a":["b"]})"},
    PatchCase{R"({"a":{"b":"c"}})", R"({"a":{"b":"d","c":null}})", R"({"a":{"b":"d"}})"},
    PatchCase{R"({"a":[{"b":"c"}]})", R"({"a":[1]})", R"({"a":[1]})"},
    PatchCase{R"(["a","b"])", R"(["c","d"])", R"(["c","d"])"},
    PatchCase{R"({"a":"b"})", R"(["c"])", R"(["c"])"},
    PatchCase{R"({"a":"foo"})", R"(null)", R"(null)"},
    PatchCase{R"({"a":"foo"})", R"("bar")", R"("bar")"},
    PatchCase{R"({"e":null})", R"({"a":1})", R"({"e":null,"a":1})"},
    PatchCase{R"([1,2])", R"({"a":"b","c":null})", R"({"a":"b"})"},
    PatchCase{R"({})", R"({"a":{"bb":{"ccc":null}}})", R"({"a":{"bb":{}}})"},
};

TEST(JsonMergePatchTest, Rfc7396Examples) {
    for (const PatchCase& example : kRfcExamples) {
        Value target = parsed(example.target);
        merge_patch(target, parsed(example.patch));
        EXPECT_EQ(target, parsed(example.result)) << example.target << " + " << example.patch;
    }
}

TEST(JsonMergePatchTest, DefaultsAndUserConfig) {
    Value config = parsed(R"({"port":8080,"log":{"level":"info","file":"a.log"},"hosts":["x"]})");
    merge_patch(config, parsed(R"({"log":{"level":"debug","file":null},"hosts":["y","z"]})"));
    EXPECT_EQ(config, parsed(R"({"port":8080,"log":{"level":"debug"},"hosts":["y","z"]})"));
    // Existing members keep their position.
    EXPECT_EQ(config.as_object().begin()->key(), "port");
}

TEST(JsonMergePatchTest, TargetKeepsItsAllocator) {
    MonotonicArena arena;
    Result<Value> target = parse(R"({"a":1})", {}, &arena);
    ASSERT_TRUE(target);
    merge_patch(*target, parsed(R"({"b":{"c":"a string longer than the small-string buffer"}})"));
    EXPECT_EQ((*target)["b"]["c"].as_string().get_allocator().resource(), &arena);
    merge_patch(*target, parsed("[1]"));
    EXPECT_EQ(target->get_allocator().resource(), &arena);
    EXPECT_EQ(*target, parsed("[1]"));
}

} // namespace
} // namespace degitx::json
