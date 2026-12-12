#include <degitx/core/hash.hpp>

#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <memory_resource>
#include <random>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace {

using degitx::hash_bytes;

// Reference values from upstream rapidhash V3 (rapidhash(), RAPIDHASH_COMPACT/FAST). The port
// was also compared bit for bit against upstream on 24k random inputs (lengths 0..2000, four
// seeds, unaligned starts) with both 128-bit multiply paths (_umul128 and __int128).
struct Vector {
    std::string_view input;
    std::uint64_t hash;
};

constexpr std::array kVectors{
    Vector{"", 0x0338dc4be2cecdaeULL},
    Vector{"a", 0x599f47df33a2e1ebULL},
    Vector{"abc", 0xcb475beafa9c0da2ULL},
    Vector{"message digest", 0x489e17c8eba5e6e7ULL},
    Vector{"abcdefghijklmnopqrstuvwxyz", 0x2e1abe6bd50a7a46ULL},
    Vector{"The quick brown fox jumps over the lazy dog", 0x91722dc8d52a3f7bULL},
};

// The constexpr path (byte-assembled reads, portable multiply) gives the same values.
static_assert(hash_bytes("abc") == 0xcb475beafa9c0da2ULL);
static_assert(hash_bytes("The quick brown fox jumps over the lazy dog") == 0x91722dc8d52a3f7bULL);
static_assert(hash_bytes(std::string_view{"abc"}, 42) == 0xc9ec8265a55d0854ULL);

TEST(Hash, MatchesRapidhashReferenceValues) {
    for (const Vector& v : kVectors) {
        EXPECT_EQ(hash_bytes(v.input), v.hash) << v.input;
        EXPECT_EQ(hash_bytes(std::as_bytes(std::span{v.input.data(), v.input.size()})), v.hash)
            << v.input;
    }
    std::string big(1000, 'x');
    for (std::size_t i = 0; i < big.size(); ++i) {
        big[i] = static_cast<char>('a' + i % 26);
    }
    EXPECT_EQ(hash_bytes(big), 0x3f1058aa643e393bULL); // exercises the 112-byte loop
    EXPECT_EQ(hash_bytes(std::string_view{"abc"}, 42), 0xc9ec8265a55d0854ULL);
}

TEST(Hash, IndependentOfAlignmentAndSpanOverload) {
    std::vector<char> buffer(300);
    std::mt19937 rng(7);
    for (char& c : buffer) {
        c = static_cast<char>(rng());
    }
    for (std::size_t len : {0U, 3U, 7U, 8U, 16U, 17U, 33U, 113U, 250U}) {
        const std::string copy(buffer.data() + 1, len);
        const std::uint64_t expected = hash_bytes(copy);
        EXPECT_EQ(hash_bytes(std::string_view{buffer.data() + 1, len}), expected) << len;
        EXPECT_EQ(hash_bytes(std::as_bytes(std::span{buffer.data() + 1, len})), expected) << len;
    }
}

// A (pointer, length) call must not compile (it would bind as string_view + seed).
template <class... Args>
concept CanHashBytes = requires(Args... args) { degitx::hash_bytes(args...); };
static_assert(!CanHashBytes<const char*, std::size_t>);
static_assert(!CanHashBytes<const char*, int>);
static_assert(CanHashBytes<std::string_view, std::uint64_t>);

TEST(Hash, EveryLengthAndSeedChangesTheValue) {
    std::set<std::uint64_t> seen;
    std::string data;
    for (int len = 0; len < 300; ++len) {
        EXPECT_TRUE(seen.insert(hash_bytes(data)).second) << len;
        data.push_back('a');
    }
    EXPECT_NE(hash_bytes(std::string_view{"abc"}, 1), hash_bytes(std::string_view{"abc"}, 2));
}

TEST(Hash, MixIsBijectiveOnASample) {
    std::unordered_set<std::uint64_t> seen;
    for (std::uint64_t i = 0; i < 100'000; ++i) {
        EXPECT_TRUE(seen.insert(degitx::hash_mix(i)).second);
    }
    EXPECT_NE(degitx::hash_mix(1), 1U);
}

TEST(Hash, CombineIsOrderDependent) {
    const std::uint64_t a = hash_bytes("a");
    const std::uint64_t b = hash_bytes("b");
    EXPECT_NE(degitx::hash_combine(a, b), degitx::hash_combine(b, a));
    EXPECT_EQ(degitx::hash_combine(a, b), degitx::hash_combine(a, b));
}

enum class Color : std::uint8_t {
    red,
    green
};

TEST(Hash, TypedHashers) {
    EXPECT_EQ(degitx::Hash<int>{}(5), degitx::Hash<int>{}(5));
    EXPECT_NE(degitx::Hash<int>{}(5), degitx::Hash<int>{}(6));
    EXPECT_EQ(degitx::Hash<Color>{}(Color::green), degitx::Hash<std::uint8_t>{}(1));
    EXPECT_EQ(degitx::Hash<double>{}(0.0), degitx::Hash<double>{}(-0.0));
    EXPECT_NE(degitx::Hash<double>{}(1.0), degitx::Hash<double>{}(2.0));
    EXPECT_EQ(degitx::Hash<float>{}(-0.0F), degitx::Hash<float>{}(0.0F));
    int x = 0;
    EXPECT_EQ(degitx::Hash<int*>{}(&x), degitx::Hash<int*>{}(&x));
    EXPECT_EQ(degitx::Hash<std::string>{}("key"), degitx::Hash<std::string_view>{}("key"));
    EXPECT_EQ(degitx::Hash<std::pmr::string>{}(std::pmr::string{"key"}),
              degitx::TransparentHash{}("key"));
}

TEST(Hash, HeterogeneousLookup) {
    std::unordered_map<std::string, int, degitx::TransparentHash, std::equal_to<>> map;
    map.emplace("alpha", 1);
    map.emplace("beta", 2);
    const std::string_view key = "beta";
    const auto it = map.find(key); // no std::string temporary
    ASSERT_NE(it, map.end());
    EXPECT_EQ(it->second, 2);
    EXPECT_EQ(map.count("alpha"), 1U);
    EXPECT_EQ(map.find(std::string_view{"gamma"}), map.end());
}

} // namespace
