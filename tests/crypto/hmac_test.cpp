// HMAC: RFC 4231 (SHA-256, SHA-512), RFC 2202 (SHA-1), keys of every length around the block
// size, and reuse of one keyed object.

#include <degitx/crypto/hmac.hpp>
#include <degitx/crypto/sha1.hpp>
#include <degitx/crypto/sha256.hpp>
#include <degitx/crypto/sha512.hpp>

#include <gtest/gtest.h>

#include <cstddef>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "crypto/helpers.hpp"

namespace degitx::crypto {
namespace {

using test::bytes;
using test::hex;
using test::pattern;
using test::repeated;

struct Case {
    std::vector<std::byte> key;
    std::vector<std::byte> data;
};

std::vector<std::byte> range(unsigned char first, unsigned char last) {
    std::vector<std::byte> out;
    for (unsigned value = first; value <= last; ++value) {
        out.push_back(static_cast<std::byte>(value));
    }
    return out;
}

std::vector<std::byte> text(std::string_view value) {
    const std::span<const std::byte> view = bytes(value);
    return {view.begin(), view.end()};
}

// RFC 4231 §4.2-4.8.
std::vector<Case> rfc4231_cases() {
    return {
        {repeated(20, 0x0b), text("Hi There")},
        {text("Jefe"), text("what do ya want for nothing?")},
        {repeated(20, 0xaa), repeated(50, 0xdd)},
        {range(0x01, 0x19), repeated(50, 0xcd)},
        {repeated(20, 0x0c), text("Test With Truncation")},
        {repeated(131, 0xaa), text("Test Using Larger Than Block-Size Key - Hash Key First")},
        {repeated(131, 0xaa),
         text("This is a test using a larger than block-size key and a larger than block-size "
              "data. The key needs to be hashed before being used by the HMAC algorithm.")},
    };
}

TEST(HmacTest, Rfc4231Sha256) {
    constexpr std::string_view kExpected[] = {
        "b0344c61d8db38535ca8afceaf0bf12b881dc200c9833da726e9376c2e32cff7",
        "5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843",
        "773ea91e36800e46854db8ebd09181a72959098b3ef8c122d9635514ced565fe",
        "82558a389a443c0ea4cc819899f2083a85f0faa3e578f8077a2e3ff46729665b",
        "a3b6167473100ee06e0c796c2955552b", // test case 5 is truncated to 128 bits
        "60e431591ee0b67f0d8a26aacbf5b77f8e0bc6213728c5140546040f0ee37f54",
        "9b09ffa71b942fcb27635fbcd5b0e944bfdc63644f0713938a7f51535c3a35e2",
    };
    const std::vector<Case> cases = rfc4231_cases();
    for (std::size_t i = 0; i < cases.size(); ++i) {
        const std::string tag = hex(Hmac<Sha256>::compute(cases[i].key, cases[i].data));
        EXPECT_EQ(tag.substr(0, kExpected[i].size()), kExpected[i]) << "case " << i + 1;
    }
}

TEST(HmacTest, Rfc4231Sha512) {
    constexpr std::string_view kExpected[] = {
        "87aa7cdea5ef619d4ff0b4241a1d6cb02379f4e2ce4ec2787ad0b30545e17cde"
        "daa833b7d6b8a702038b274eaea3f4e4be9d914eeb61f1702e696c203a126854",
        "164b7a7bfcf819e2e395fbe73b56e0a387bd64222e831fd610270cd7ea250554"
        "9758bf75c05a994a6d034f65f8f0e6fdcaeab1a34d4a6b4b636e070a38bce737",
        "fa73b0089d56a284efb0f0756c890be9b1b5dbdd8ee81a3655f83e33b2279d39"
        "bf3e848279a722c806b485a47e67c807b946a337bee8942674278859e13292fb",
        "b0ba465637458c6990e5a8c5f61d4af7e576d97ff94b872de76f8050361ee3db"
        "a91ca5c11aa25eb4d679275cc5788063a5f19741120c4f2de2adebeb10a298dd",
        "415fad6271580a531d4179bc891d87a6",
        "80b24263c7c1a3ebb71493c1dd7be8b49b46d1f41b4aeec1121b013783f8f352"
        "6b56d037e05f2598bd0fd2215d6a1e5295e64f73f63f0aec8b915a985d786598",
        "e37b6a775dc87dbaa4dfa9f96e5e3ffddebd71f8867289865df5a32d20cdc944"
        "b6022cac3c4982b10d5eeb55c3e4de15134676fb6de0446065c97440fa8c6a58",
    };
    const std::vector<Case> cases = rfc4231_cases();
    for (std::size_t i = 0; i < cases.size(); ++i) {
        const std::string tag = hex(Hmac<Sha512>::compute(cases[i].key, cases[i].data));
        EXPECT_EQ(tag.substr(0, kExpected[i].size()), kExpected[i]) << "case " << i + 1;
    }
}

TEST(HmacTest, Rfc2202Sha1) {
    const std::vector<Case> cases = {
        {repeated(20, 0x0b), text("Hi There")},
        {text("Jefe"), text("what do ya want for nothing?")},
        {repeated(20, 0xaa), repeated(50, 0xdd)},
        {range(0x01, 0x19), repeated(50, 0xcd)},
        {repeated(80, 0xaa), text("Test Using Larger Than Block-Size Key - Hash Key First")},
        {repeated(80, 0xaa),
         text("Test Using Larger Than Block-Size Key and Larger Than One Block-Size Data")},
    };
    constexpr std::string_view kExpected[] = {
        "b617318655057264e28bc0b6fb378c8ef146be00", "effcdf6ae5eb2fa2d27416d5f184df9c259a7c79",
        "125d7342b9ac11cd91a39af48aa17b4f63f175d3", "4c9007f4026250c6bc8414f9bf50c86c2d7235da",
        "aa4ae5e15272d00e95705637ce8a3b55ed402112", "e8e99d0f45237d786d6bbaa7965c7808bbff1a91",
    };
    for (std::size_t i = 0; i < cases.size(); ++i) {
        EXPECT_EQ(hex(Hmac<Sha1>::compute(cases[i].key, cases[i].data)), kExpected[i])
            << "case " << i + 1;
    }
}

// Keys of length 0 .. 2 * block size + 1 (shorter than, equal to and longer than a block),
// tags chained into one hash.
template <class Hash>
std::string key_lengths_digest() {
    Hash outer;
    for (std::size_t n = 0; n <= (2 * Hash::kBlockSize) + 1; ++n) {
        outer.update(Hmac<Hash>::compute(pattern(n), bytes("message")));
    }
    return hex(outer.finish());
}

TEST(HmacTest, EveryKeyLengthAroundTheBlockSize) {
    EXPECT_EQ(key_lengths_digest<Sha1>(), "20beebef9c3a94e078c6d5dc25f1533901cee9c9");
    EXPECT_EQ(key_lengths_digest<Sha256>(),
              "3b6f170491f231b3a5d255d3dca191cd190ee5129e6230c9a8df68df0456c2b6");
    EXPECT_EQ(key_lengths_digest<Sha512>(),
              "6dda5334890d57c043cefe6626b4f09b7acf1eceebc4c33759718ae7d5dcdadf"
              "588b3854b093a6c7cb990508dc1c80441c951648d59ac870631cf721e03da47b");
}

TEST(HmacTest, OneKeyedObjectServesManyMessages) {
    Hmac<Sha256> mac("Jefe");
    mac.update("what do ya ");
    mac.update("want for nothing?");
    const auto first = mac.finish();
    EXPECT_EQ(hex(first), "5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843");

    mac.update("what do ya want for nothing?");
    EXPECT_EQ(mac.finish(), first);

    mac.update("discarded");
    mac.reset();
    mac.update("what do ya want for nothing?");
    EXPECT_EQ(mac.finish(), first);
}

TEST(HmacTest, CopiesAreIndependent) {
    Hmac<Sha512> mac("Jefe");
    mac.update("what do ya ");
    Hmac<Sha512> copy = mac;
    mac.update("want for nothing?");
    copy.update("want for nothing?");
    EXPECT_EQ(mac.finish(), copy.finish());

    Hmac<Sha512> moved = std::move(copy);
    moved.update("what do ya want for nothing?");
    EXPECT_EQ(moved.finish(), Hmac<Sha512>::compute("Jefe", "what do ya want for nothing?"));
}

TEST(HmacTest, EmptyKeyAndEmptyMessage) {
    // Python: hmac.new(b"", b"", "sha256").hexdigest()
    EXPECT_EQ(hex(Hmac<Sha256>::compute("", "")),
              "b613679a0814d9ec772f95d778c35fc5ff1697c493715653c6c712144292c5ad");
}

} // namespace
} // namespace degitx::crypto
