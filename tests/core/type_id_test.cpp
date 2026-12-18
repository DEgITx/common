#include <degitx/core/hash_map.hpp>
#include <degitx/core/type_id.hpp>

#include <gtest/gtest.h>

#include <cstdint>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace degitx::type_id_test {

struct Plain {};
class Klass {};
enum class Color : std::uint8_t {
    red
};
union Both {
    int i;
    float f;
};
template <class A, class B>
struct Pair {};
template <int N>
struct Sized {};
namespace inner {
struct Nested {};
} // namespace inner

} // namespace degitx::type_id_test

namespace degitx {
namespace {

using namespace type_id_test;

TEST(TypeIdTest, NamesAreNormalizedAcrossCompilers) {
    EXPECT_EQ(type_name<int>(), "int");
    EXPECT_EQ(type_name<unsigned int>(), "unsigned int");
    EXPECT_EQ(type_name<long long>(), "long long");                   // MSVC prints __int64
    EXPECT_EQ(type_name<unsigned long long>(), "unsigned long long"); // GCC: long long unsigned int
    EXPECT_EQ(type_name<long>(), "long");                             // GCC: long int
    EXPECT_EQ(type_name<unsigned long>(), "unsigned long");           // GCC: long unsigned int
    EXPECT_EQ(type_name<short>(), "short");                           // GCC: short int
    EXPECT_EQ(type_name<unsigned short>(), "unsigned short");         // GCC: short unsigned int
    EXPECT_EQ(type_name<unsigned char>(), "unsigned char");
    EXPECT_EQ(type_name<long double>(), "long double");
    EXPECT_EQ((type_name<Pair<long, unsigned long long>>()),
              "degitx::type_id_test::Pair<long,unsigned long long>");
    EXPECT_EQ(type_name<Plain>(), "degitx::type_id_test::Plain"); // no `struct ` from MSVC
    EXPECT_EQ(type_name<Klass>(), "degitx::type_id_test::Klass");
    EXPECT_EQ(type_name<Color>(), "degitx::type_id_test::Color");
    EXPECT_EQ(type_name<Both>(), "degitx::type_id_test::Both");
    EXPECT_EQ(type_name<inner::Nested>(), "degitx::type_id_test::inner::Nested");
    EXPECT_EQ(
        (type_name<Pair<Plain, Klass>>()),
        "degitx::type_id_test::Pair<degitx::type_id_test::Plain,degitx::type_id_test::Klass>");
    EXPECT_EQ((type_name<Pair<int, Pair<int, int>>>()),
              "degitx::type_id_test::Pair<int,degitx::type_id_test::Pair<int,int>>");
    EXPECT_EQ(type_name<Sized<3>>(), "degitx::type_id_test::Sized<3>");
    EXPECT_EQ(type_name<const int*>(), "const int*");
    EXPECT_EQ(type_name<Plain&>(), "degitx::type_id_test::Plain&");
}

TEST(TypeIdTest, NameIsNullTerminatedStaticStorage) {
    constexpr std::string_view name = type_name<Plain>();
    EXPECT_EQ(name.data()[name.size()], '\0');
    EXPECT_EQ(name.data(), type_name<Plain>().data()); // one copy per type
}

TEST(TypeIdTest, IdsAreDistinctStableAndCompileTime) {
    constexpr TypeId plain = type_id<Plain>();
    static_assert(!plain.is_null());
    static_assert(type_id<Plain>() == plain);
    static_assert(type_id<Plain>() != type_id<Klass>());
    static_assert(type_id<int>() != type_id<unsigned int>());
    static_assert(type_id<Pair<int, Plain>>() != type_id<Pair<Plain, int>>());
    EXPECT_EQ(plain.value(), hash_bytes(type_name<Plain>()));
    EXPECT_TRUE(TypeId{}.is_null());
    EXPECT_NE(TypeId{}, plain);
}

TEST(TypeIdTest, IsAKeyForHashContainers) {
    HashMap<TypeId, int> handlers;
    handlers[type_id<Plain>()] = 1;
    handlers[type_id<Klass>()] = 2;
    EXPECT_EQ(*handlers.get(type_id<Plain>()), 1);
    EXPECT_EQ(*handlers.get(type_id<Klass>()), 2);
    EXPECT_EQ(handlers.get(type_id<Color>()), nullptr);
    std::unordered_map<TypeId, int, Hash<TypeId>> standard{{type_id<int>(), 3}};
    EXPECT_EQ(standard.at(type_id<int>()), 3);
}

} // namespace
} // namespace degitx
