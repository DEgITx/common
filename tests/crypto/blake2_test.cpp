#include <degitx/core/random.hpp>
#include <degitx/crypto/blake2.hpp>
#include <degitx/crypto/hkdf.hpp>
#include <degitx/crypto/hmac.hpp>
#include <degitx/crypto/memory.hpp>

#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <type_traits>
#include <vector>

#include "helpers.hpp"

namespace degitx::crypto {
namespace {

using test::bytes;
using test::hex;
using test::pattern;

static_assert(HashFunction<Blake2s>);
static_assert(HashFunction<Blake2b>);
static_assert(std::is_trivially_copyable_v<Blake2s>);

TEST(Blake2Test, RfcExamples) {
    // RFC 7693 appendices A and B.
    EXPECT_EQ(hex(Blake2b::hash("abc")),
              "ba80a53f981c4d0d6a2797b69f12f6e94c212f14685ac4b74b12bb6fdbffa2d1"
              "7d87c5392aab792dc252d5de4533cc9518d38aa8dbf1925ab92386edd4009923");
    EXPECT_EQ(hex(Blake2s::hash("abc")),
              "508c5e8c327c14e2e1a72ba34eeb452f37458b209ed63a294d999b4c86675982");
}

TEST(Blake2Test, EmptyMessage) {
    // hashlib.blake2s(b"") / blake2b(b"").
    EXPECT_EQ(hex(Blake2s::hash("")),
              "69217a3079908094e11121d042354a7c1f55b6482ca1a51e1b250dfd1ed0eef9");
    EXPECT_EQ(hex(Blake2b::hash("")),
              "786a02f742015903c6c6fd852552d272912f4740e15847618a86e217f71f5419"
              "d25e1031afee585313896444934eb04b903a685b1448b755d56f701afe9be2ce");
}

// RFC 7693 appendix E: a hash over unkeyed and keyed hashes of several lengths and digest
// sizes, from a deterministic sequence. Exercises keys, short digests and block boundaries.
std::vector<std::byte> selftest_sequence(std::size_t size, std::uint32_t seed) {
    std::vector<std::byte> out(size);
    std::uint32_t a = 0xDEAD4BADU * seed;
    std::uint32_t b = 1;
    for (std::byte& byte : out) {
        const std::uint32_t t = a + b;
        a = b;
        b = t;
        byte = static_cast<std::byte>(t >> 24U);
    }
    return out;
}

template <class Hash>
std::string selftest(std::span<const std::size_t> digest_sizes,
                     std::span<const std::size_t> input_sizes) {
    Hash grand({}, 32);
    for (const std::size_t digest_size : digest_sizes) {
        for (const std::size_t input_size : input_sizes) {
            const std::vector<std::byte> input =
                selftest_sequence(input_size, static_cast<std::uint32_t>(input_size));
            std::vector<std::byte> digest(digest_size);
            Hash unkeyed({}, digest_size);
            unkeyed.update(input);
            unkeyed.finish(digest);
            grand.update(digest);
            const std::vector<std::byte> key =
                selftest_sequence(digest_size, static_cast<std::uint32_t>(digest_size));
            Hash keyed(key, digest_size);
            keyed.update(input);
            keyed.finish(digest);
            grand.update(digest);
        }
    }
    std::array<std::byte, 32> result{};
    grand.finish(result);
    return hex(result);
}

TEST(Blake2Test, RfcSelfTest) {
    constexpr std::array<std::size_t, 4> kBlake2bDigests{20, 32, 48, 64};
    constexpr std::array<std::size_t, 6> kBlake2bInputs{0, 3, 128, 129, 255, 1024};
    EXPECT_EQ(selftest<Blake2b>(kBlake2bDigests, kBlake2bInputs),
              "c23a7800d98123bd10f506c61e29da5603d763b8bbad2e737f5e765a7bccd475");
    constexpr std::array<std::size_t, 4> kBlake2sDigests{16, 20, 28, 32};
    constexpr std::array<std::size_t, 6> kBlake2sInputs{0, 3, 64, 65, 255, 1024};
    EXPECT_EQ(selftest<Blake2s>(kBlake2sDigests, kBlake2sInputs),
              "6a411f08ce25adcdfb02aba641451cec53c598b24f4fc787fbdc88797f4c1dfe");
}

TEST(Blake2Test, KeyedShortDigest) {
    // hashlib.blake2b(b"abc", key=bytes(range(64)), digest_size=20).
    std::vector<std::byte> key(64);
    for (std::size_t i = 0; i < key.size(); ++i) {
        key[i] = static_cast<std::byte>(i);
    }
    Blake2b mac(key, 20);
    EXPECT_EQ(mac.digest_size(), 20U);
    mac.update("abc");
    std::array<std::byte, 20> tag{};
    mac.finish(tag);
    EXPECT_EQ(hex(tag), "f3464811aec9776024bd78c73dbaad63a62c509b");
}

TEST(Blake2Test, MacIsTheKeyedHash) {
    const std::vector<std::byte> key = pattern(32);
    const std::vector<std::byte> data = pattern(300);
    Blake2s keyed(key);
    keyed.update(data);
    EXPECT_EQ(Blake2s::mac(key, data), keyed.finish());
    // A key changes the hash: it is not the unkeyed hash of key | data.
    EXPECT_NE(Blake2s::mac(key, data), Blake2s::hash(data));
}

TEST(Blake2Test, KeyedEmptyMessageHashesTheKeyBlock) {
    // With a key and no data, the padded key is the final block (RFC 7693 §3.3).
    // hashlib.blake2s(b"", key=b"key").
    EXPECT_EQ(hex(Blake2s::mac(bytes("key"), {})),
              "a65f92611fdc3722a305edf1ed575947aa86209290344f817e45c3a4edfddad9");
}

template <class Hash>
void expect_any_split_gives_the_same_digest() {
    const std::vector<std::byte> data = pattern((3 * Hash::kBlockSize) + 5);
    const typename Hash::Digest whole = Hash::hash(data);
    Xoshiro256PlusPlus rng(20261217);
    for (int round = 0; round < 200; ++round) {
        Hash hash;
        std::size_t done = 0;
        while (done < data.size()) {
            const auto take = static_cast<std::size_t>(uniform_below(rng, data.size() - done + 1));
            hash.update(std::span{data}.subspan(done, take));
            done += take;
        }
        ASSERT_EQ(hash.finish(), whole) << "round " << round;
    }
}

TEST(Blake2Test, AnySplitGivesTheSameDigest) {
    expect_any_split_gives_the_same_digest<Blake2s>();
    expect_any_split_gives_the_same_digest<Blake2b>();
}

TEST(Blake2Test, ExactBlocksAreNotFinalizedEarly) {
    // A full block is the last one only if nothing follows: messages of whole blocks fed one
    // block at a time give the one-shot digest, which is hashlib's.
    const auto by_blocks = [](auto hash, std::span<const std::byte> data) {
        for (std::size_t i = 0; i < data.size(); i += decltype(hash)::kBlockSize) {
            hash.update(data.subspan(i, decltype(hash)::kBlockSize));
        }
        return hex(hash.finish()).substr(0, 16);
    };
    EXPECT_EQ(by_blocks(Blake2s{}, pattern(64)), hex(Blake2s::hash(pattern(64))).substr(0, 16));
    EXPECT_EQ(by_blocks(Blake2s{}, pattern(128)), hex(Blake2s::hash(pattern(128))).substr(0, 16));
    EXPECT_EQ(by_blocks(Blake2b{}, pattern(256)), hex(Blake2b::hash(pattern(256))).substr(0, 16));
    // hashlib.blake2s(pattern(64)).hexdigest()[:16], hashlib.blake2b(pattern(256)).
    EXPECT_EQ(hex(Blake2s::hash(pattern(64))).substr(0, 16), "72e147956ca539d8");
    EXPECT_EQ(hex(Blake2b::hash(pattern(256))).substr(0, 16), "f552db3d0ed73999");
}

TEST(Blake2Test, FinishStartsTheNextMessageWithTheSameKey) {
    Blake2s mac(bytes("key"), 16);
    mac.update("one");
    std::array<std::byte, 16> first{};
    mac.finish(first);
    mac.update("one");
    std::array<std::byte, 16> again{};
    mac.finish(again);
    EXPECT_EQ(first, again);
    mac.update("drop");
    mac.reset();
    mac.update("one");
    mac.finish(again);
    EXPECT_EQ(first, again);
}

TEST(Blake2Test, CopyForksTheComputation) {
    Blake2b hash;
    hash.update("common prefix ");
    Blake2b fork = hash;
    hash.update("a");
    fork.update("b");
    EXPECT_EQ(hash.finish(), Blake2b::hash("common prefix a"));
    EXPECT_EQ(fork.finish(), Blake2b::hash("common prefix b"));
}

TEST(Blake2Test, WorksWithHmacAndHkdf) {
    // hmac.new(b"key", b"The quick brown fox jumps over the lazy dog", hashlib.blake2s): the
    // HMAC Noise's BLAKE2s suites use.
    EXPECT_EQ(hex(Hmac<Blake2s>::compute("key", "The quick brown fox jumps over the lazy dog")),
              "f93215bb90d4af4c3061cd932fb169fb8bb8a91d0b4022baea1271e1323cd9a0");
    std::array<std::byte, 40> out{};
    EXPECT_TRUE(hkdf<Blake2s>(bytes("salt"), bytes("ikm"), bytes("info"), out).has_value());
}

TEST(Blake2Test, KeyedObjectCanBeWiped) {
    Blake2s mac(bytes("secret key"));
    secure_zero_object(mac);
    const auto* raw = reinterpret_cast<const unsigned char*>(&mac);
    for (std::size_t i = 0; i < sizeof(mac); ++i) {
        ASSERT_EQ(raw[i], 0U);
    }
}

} // namespace
} // namespace degitx::crypto
