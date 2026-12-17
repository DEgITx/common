// SHA-1, SHA-256, SHA-512: FIPS 180 examples, every message length across block boundaries,
// and every way of splitting the input into update() calls. The SHA-1 and SHA-256 kernels this
// machine runs (SHA-NI, ARMv8 or portable) against the portable ones.

#include <degitx/core/random.hpp>
#include <degitx/crypto/sha1.hpp>
#include <degitx/crypto/sha256.hpp>
#include <degitx/crypto/sha512.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "crypto/helpers.hpp"

namespace degitx::crypto {
namespace {

using test::bytes;
using test::hex;
using test::pattern;

constexpr std::string_view kTwoBlock448 =
    "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
constexpr std::string_view kTwoBlock896 =
    "abcdefghbcdefghicdefghijdefghijkefghijklfghijklmghijklmnhijklmnoijklmnopjklmnopqklmnopqrlmnop"
    "qrsmnopqrstnopqrstu";

struct Expected {
    std::string_view empty;
    std::string_view abc;
    std::string_view two_block_448;
    std::string_view two_block_896;
    std::string_view million_a;
    // The hash of the concatenated digests of pattern(0) ... pattern(600).
    std::string_view all_lengths;
};

template <class Hash>
struct Vectors;

template <>
struct Vectors<Sha1> {
    static constexpr Expected kExpected{
        .empty = "da39a3ee5e6b4b0d3255bfef95601890afd80709",
        .abc = "a9993e364706816aba3e25717850c26c9cd0d89d",
        .two_block_448 = "84983e441c3bd26ebaae4aa1f95129e5e54670f1",
        .two_block_896 = "a49b2446a02c645bf419f995b67091253a04a259",
        .million_a = "34aa973cd4c4daa4f61eeb2bdbad27316534016f",
        .all_lengths = "58f198443542b656fbd6136185809ce3e58ddcc7",
    };
};

template <>
struct Vectors<Sha256> {
    static constexpr Expected kExpected{
        .empty = "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855",
        .abc = "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad",
        .two_block_448 = "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1",
        .two_block_896 = "cf5b16a778af8380036ce59e7b0492370b249b11e8f07a51afac45037afee9d1",
        .million_a = "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0",
        .all_lengths = "95c4721af5233e7104c1359288be0221c1f60386643b6f4a5b70ffbe57a32772",
    };
};

template <>
struct Vectors<Sha512> {
    static constexpr Expected kExpected{
        .empty = "cf83e1357eefb8bdf1542850d66d8007d620e4050b5715dc83f4a921d36ce9ce"
                 "47d0d13c5d85f2b0ff8318d2877eec2f63b931bd47417a81a538327af927da3e",
        .abc = "ddaf35a193617abacc417349ae20413112e6fa4e89a97ea20a9eeee64b55d39a"
               "2192992a274fc1a836ba3c23a3feebbd454d4423643ce80e2a9ac94fa54ca49f",
        .two_block_448 = "204a8fc6dda82f0a0ced7beb8e08a41657c16ef468b228a8279be331a703c335"
                         "96fd15c13b1b07f9aa1d3bea57789ca031ad85c7a71dd70354ec631238ca3445",
        .two_block_896 = "8e959b75dae313da8cf4f72814fc143f8f7779c6eb9f7fa17299aeadb6889018"
                         "501d289e4900f7e4331b99dec4b5433ac7d329eeb6dd26545e96e55b874be909",
        .million_a = "e718483d0ce769644e2e42c7bc15b4638e1f98b13b2044285632a803afa973eb"
                     "de0ff244877ea60a4cb0432ce577c31beb009c5c2c49aa2e4eadb217ad8cc09b",
        .all_lengths = "38180ddb37ca7b653626d20605ae332183649c4261cccca8051ebb018cb077d7"
                       "cb4b0d2351e09b353998548bf67a747e5c3cc961ab18b66beb4bf8521c904a99",
    };
};

template <class Hash>
class ShaTest : public ::testing::Test {
protected:
    static constexpr const Expected& kExpected = Vectors<Hash>::kExpected;
};

using HashTypes = ::testing::Types<Sha1, Sha256, Sha512>;
TYPED_TEST_SUITE(ShaTest, HashTypes);

TYPED_TEST(ShaTest, FipsExamples) {
    const Expected& expected = TestFixture::kExpected;
    EXPECT_EQ(hex(TypeParam::hash("")), expected.empty);
    EXPECT_EQ(hex(TypeParam::hash("abc")), expected.abc);
    EXPECT_EQ(hex(TypeParam::hash(kTwoBlock448)), expected.two_block_448);
    EXPECT_EQ(hex(TypeParam::hash(kTwoBlock896)), expected.two_block_896);
}

TYPED_TEST(ShaTest, MillionTimesA) {
    // Fed in uneven pieces so the buffered and the direct path both carry the bulk.
    const std::string piece(997, 'a');
    TypeParam hash;
    std::size_t left = 1'000'000;
    while (left > 0) {
        const std::size_t n = std::min(left, piece.size());
        hash.update(std::string_view{piece}.substr(0, n));
        left -= n;
    }
    EXPECT_EQ(hex(hash.finish()), TestFixture::kExpected.million_a);
}

TYPED_TEST(ShaTest, EveryLengthAcrossBlockBoundaries) {
    // Lengths 0..600 cover the one- and two-block padding cases several times over, for
    // both block sizes; the digests are chained so one expected value checks them all.
    const std::vector<std::byte> data = pattern(600);
    TypeParam outer;
    for (std::size_t n = 0; n <= data.size(); ++n) {
        outer.update(TypeParam::hash(std::span{data}.first(n)));
    }
    EXPECT_EQ(hex(outer.finish()), TestFixture::kExpected.all_lengths);
}

TYPED_TEST(ShaTest, AnySplitGivesTheSameDigest) {
    const std::vector<std::byte> data = pattern((2 * TypeParam::kBlockSize) + 3);
    for (const std::size_t size : {std::size_t{0}, TypeParam::kBlockSize - 9, TypeParam::kBlockSize,
                                   TypeParam::kBlockSize + 1, data.size()}) {
        const std::span<const std::byte> message = std::span{data}.first(size);
        const auto expected = TypeParam::hash(message);
        for (std::size_t first = 0; first <= size; ++first) {
            for (std::size_t second = first; second <= size; ++second) {
                TypeParam hash;
                hash.update(message.first(first));
                hash.update(message.subspan(first, second - first));
                hash.update(message.subspan(second));
                ASSERT_EQ(hash.finish(), expected) << size << " " << first << " " << second;
            }
        }
    }
}

TYPED_TEST(ShaTest, ByteAtATime) {
    // librats' SHA-1 fed bytes one by one; the result must not depend on it either way.
    const std::vector<std::byte> data = pattern(3 * TypeParam::kBlockSize);
    TypeParam hash;
    for (const std::byte b : data) {
        hash.update(std::span{&b, 1});
    }
    EXPECT_EQ(hash.finish(), TypeParam::hash(data));
}

TYPED_TEST(ShaTest, FinishStartsANewMessage) {
    TypeParam hash;
    hash.update("abc");
    EXPECT_EQ(hex(hash.finish()), TestFixture::kExpected.abc);
    EXPECT_EQ(hex(hash.finish()), TestFixture::kExpected.empty);
    hash.update("abc");
    EXPECT_EQ(hex(hash.finish()), TestFixture::kExpected.abc);
}

TYPED_TEST(ShaTest, ResetDropsInput) {
    TypeParam hash;
    hash.update("something else entirely, longer than nothing");
    hash.reset();
    hash.update("abc");
    EXPECT_EQ(hex(hash.finish()), TestFixture::kExpected.abc);
}

TYPED_TEST(ShaTest, CopyForksTheComputation) {
    TypeParam prefix;
    prefix.update("ab");
    TypeParam fork = prefix;
    fork.update("c");
    prefix.update(std::string_view{"c"});
    EXPECT_EQ(hex(fork.finish()), TestFixture::kExpected.abc);
    EXPECT_EQ(hex(prefix.finish()), TestFixture::kExpected.abc);
}

// Empty spans and views may carry a null pointer; with input already buffered, it used to reach
// memcpy (UBSan: null pointer passed as argument 2), e.g. from HKDF with empty info.
TYPED_TEST(ShaTest, EmptyUpdatesWithNullDataChangeNothing) {
    TypeParam hash;
    hash.update(std::span<const std::byte>{});
    hash.update("ab");
    hash.update(std::span<const std::byte>{});
    hash.update(std::string_view{});
    hash.update("c");
    EXPECT_EQ(hex(hash.finish()), TestFixture::kExpected.abc);
}

TYPED_TEST(ShaTest, TextAndBytesAgree) {
    EXPECT_EQ(TypeParam::hash("abc"), TypeParam::hash(bytes("abc")));
    EXPECT_EQ(TypeParam::hash(kTwoBlock896).size(), TypeParam::kDigestSize);
}

// --- Kernels -----------------------------------------------------------------------------------

// "abc" padded to one block: the message, 0x80, zeros, and its length in bits (24).
std::array<std::byte, 64> padded_abc() {
    std::array<std::byte, 64> block{};
    block[0] = std::byte{'a'};
    block[1] = std::byte{'b'};
    block[2] = std::byte{'c'};
    block[3] = std::byte{0x80};
    block[63] = std::byte{24};
    return block;
}

template <std::size_t N>
std::string state_hex(const std::array<std::uint32_t, N>& state) {
    std::string text;
    for (const std::uint32_t word : state) {
        text += std::format("{:08x}", word);
    }
    return text;
}

// Each kernel on its own, so the portable one meets a known answer also on machines whose Sha1
// and Sha256 run the hardware one (and the other way round).
TEST(ShaKernelTest, EachKernelGivesTheFipsAnswer) {
    RecordProperty("sha1_hardware", detail::sha1_is_hardware() ? "yes" : "no");
    RecordProperty("sha256_hardware", detail::sha256_is_hardware() ? "yes" : "no");
    const std::array<std::byte, 64> block = padded_abc();

    constexpr std::array<std::uint32_t, 5> kSha1Initial{0x67452301, 0xefcdab89, 0x98badcfe,
                                                        0x10325476, 0xc3d2e1f0};
    std::array<std::uint32_t, 5> sha1 = kSha1Initial;
    detail::sha1_compress(sha1, block);
    EXPECT_EQ(state_hex(sha1), Vectors<Sha1>::kExpected.abc);
    sha1 = kSha1Initial;
    detail::sha1_compress_portable(sha1, block);
    EXPECT_EQ(state_hex(sha1), Vectors<Sha1>::kExpected.abc);

    constexpr std::array<std::uint32_t, 8> kSha256Initial{0x6a09e667, 0xbb67ae85, 0x3c6ef372,
                                                          0xa54ff53a, 0x510e527f, 0x9b05688c,
                                                          0x1f83d9ab, 0x5be0cd19};
    std::array<std::uint32_t, 8> sha256 = kSha256Initial;
    detail::sha256_compress(sha256, block);
    EXPECT_EQ(state_hex(sha256), Vectors<Sha256>::kExpected.abc);
    sha256 = kSha256Initial;
    detail::sha256_compress_portable(sha256, block);
    EXPECT_EQ(state_hex(sha256), Vectors<Sha256>::kExpected.abc);
}

// From arbitrary states over runs of 0 to 9 blocks: a kernel that mishandles its state layout
// between blocks, or one lane of it, differs here even where the digests above agree.
template <std::size_t N, class Compress, class Portable>
void expect_same_kernels(Compress compress, Portable portable) {
    Xoshiro256PlusPlus rng(20261216);
    for (int trial = 0; trial < 500; ++trial) {
        std::array<std::uint32_t, N> start{};
        for (std::uint32_t& word : start) {
            word = static_cast<std::uint32_t>(rng());
        }
        std::vector<std::byte> blocks(64 * static_cast<std::size_t>(uniform_below(rng, 10)));
        fill_random(rng, std::span{blocks});
        std::array<std::uint32_t, N> expected = start;
        portable(expected, blocks);
        std::array<std::uint32_t, N> actual = start;
        compress(actual, blocks);
        ASSERT_EQ(actual, expected) << "trial " << trial << ", " << blocks.size() << " bytes";
    }
}

TEST(ShaKernelTest, Sha1KernelMatchesThePortableOne) {
    expect_same_kernels<5>(&detail::sha1_compress, &detail::sha1_compress_portable);
}

TEST(ShaKernelTest, Sha256KernelMatchesThePortableOne) {
    expect_same_kernels<8>(&detail::sha256_compress, &detail::sha256_compress_portable);
}

} // namespace
} // namespace degitx::crypto
