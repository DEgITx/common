#include <degitx/core/version.hpp>

#include <gtest/gtest.h>

#include <format>
#include <string>

namespace {

TEST(Version, LibraryMatchesHeaders) {
    EXPECT_EQ(degitx::library_version(), degitx::kVersion);
}

TEST(Version, StringMatchesNumbers) {
    const degitx::Version v = degitx::library_version();
    EXPECT_EQ(degitx::library_version_string(), std::format("{}.{}.{}", v.major, v.minor, v.patch));
}

// Ordering is checked at compile time only. With clang-cl 19 at /Od, a translation unit that
// has both a constant-evaluated `<` and a runtime `<` (e.g. EXPECT_LT) on a type with defaulted
// operator<=> emits a call to MSVC STL's consteval std::_Literal_zero constructor and fails to
// link (see CLAUDE.md, known toolchain issues).
static_assert(degitx::Version{0, 9, 9} < degitx::Version{1, 0, 0});
static_assert(degitx::Version{1, 0, 0} < degitx::Version{1, 0, 1});
static_assert(degitx::Version{1, 2, 3} > degitx::Version{1, 2, 2});
static_assert(degitx::Version{1, 2, 3} == degitx::Version{1, 2, 3});

TEST(Version, EqualityComparesAllFields) {
    const degitx::Version v{1, 2, 3};
    EXPECT_EQ(v, (degitx::Version{1, 2, 3}));
    EXPECT_NE(v, (degitx::Version{0, 2, 3}));
    EXPECT_NE(v, (degitx::Version{1, 0, 3}));
    EXPECT_NE(v, (degitx::Version{1, 2, 0}));
}

} // namespace
