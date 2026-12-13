// DEGITX_JSON_FIELDS at its maximum arity. With MSVC this file is compiled with the traditional
// preprocessor (/Zc:preprocessor-), as consumers may be, to check that the macros work there.

#include <degitx/json/bind.hpp>

#include <gtest/gtest.h>

#include <cstdint>
#include <string>

namespace degitx::json {
namespace {

struct Wide {
    int f1 = 0;
    int f2 = 0;
    int f3 = 0;
    int f4 = 0;
    int f5 = 0;
    int f6 = 0;
    int f7 = 0;
    int f8 = 0;
    int f9 = 0;
    int f10 = 0;
    int f11 = 0;
    int f12 = 0;
    int f13 = 0;
    int f14 = 0;
    int f15 = 0;
    int f16 = 0;
    int f17 = 0;
    int f18 = 0;
    int f19 = 0;
    int f20 = 0;
    int f21 = 0;
    int f22 = 0;
    int f23 = 0;
    int f24 = 0;
    int f25 = 0;
    int f26 = 0;
    int f27 = 0;
    int f28 = 0;
    int f29 = 0;
    int f30 = 0;
    int f31 = 0;
    int f32 = 0;
    int f33 = 0;
    int f34 = 0;
    int f35 = 0;
    int f36 = 0;
    int f37 = 0;
    int f38 = 0;
    int f39 = 0;
    int f40 = 0;
    int f41 = 0;
    int f42 = 0;
    int f43 = 0;
    int f44 = 0;
    int f45 = 0;
    int f46 = 0;
    int f47 = 0;
    int f48 = 0;
    int f49 = 0;
    int f50 = 0;
    int f51 = 0;
    int f52 = 0;
    int f53 = 0;
    int f54 = 0;
    int f55 = 0;
    int f56 = 0;
    int f57 = 0;
    int f58 = 0;
    int f59 = 0;
    int f60 = 0;
    int f61 = 0;
    int f62 = 0;
    int f63 = 0;
    int f64 = 0;
};
DEGITX_JSON_FIELDS(Wide, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12, f13, f14, f15, f16, f17,
                   f18, f19, f20, f21, f22, f23, f24, f25, f26, f27, f28, f29, f30, f31, f32, f33,
                   f34, f35, f36, f37, f38, f39, f40, f41, f42, f43, f44, f45, f46, f47, f48, f49,
                   f50, f51, f52, f53, f54, f55, f56, f57, f58, f59, f60, f61, f62, f63, f64);

enum class Single : std::uint8_t {
    only
};
DEGITX_JSON_ENUM(Single, only);

struct Narrow {
    Single single = Single::only;
};
DEGITX_JSON_FIELDS(Narrow, single);

TEST(JsonBindMacroTest, SixtyFourFields) {
    Wide wide;
    wide.f1 = 1;
    wide.f64 = 64;
    const std::string text = write(wide);
    EXPECT_TRUE(text.starts_with(R"({"f1":1,"f2":0,)"));
    EXPECT_TRUE(text.ends_with(R"("f63":0,"f64":64})"));
    Result<Wide> back = parse<Wide>(text);
    ASSERT_TRUE(back) << back.error().message();
    EXPECT_EQ(back->f64, 64);
}

TEST(JsonBindMacroTest, SingleField) {
    EXPECT_EQ(write(Narrow{}), R"({"single":"only"})");
}

} // namespace
} // namespace degitx::json
