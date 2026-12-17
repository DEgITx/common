#include <degitx/core/random.hpp>
#include <degitx/crypto/x25519.hpp>

#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <span>
#include <string_view>

#include "helpers.hpp"

namespace degitx::crypto {
namespace {

using test::hex;
using test::unhex_array;

X25519::Key multiply_hex(std::string_view scalar, std::string_view u) {
    return X25519::multiply(unhex_array<32>(scalar), unhex_array<32>(u));
}

TEST(X25519Test, RfcVectors) {
    // RFC 7748 §5.2.
    EXPECT_EQ(hex(multiply_hex("a546e36bf0527c9d3b16154b82465edd62144c0ac1fc5a18506a2244ba449ac4",
                               "e6db6867583030db3594c1a424b15f7c726624ec26b3353b10a903a6d0ab1c4c")),
              "c3da55379de9c6908e94ea4df28d084f32eccf03491c71f754b4075577a28552");
    EXPECT_EQ(hex(multiply_hex("4b66e9d4d1b4673c5ad22691957d6af5c11b6421e0ea01d42ca4169e7918ba0d",
                               "e5210f12786811d3f4b7959d0538ae2c31dbe7106fc03c3efc4cd549c715a493")),
              "95cbde9476e8907d7aade45cb4b873f88b595a68799fa152e6f8f7647aac7957");
}

// RFC 7748 §5.2 iterations: k = X25519(k, u), u = old k, from k = u = 9.
template <class Function>
std::string iterate(int times, Function&& function) {
    X25519::Key k{std::byte{9}};
    X25519::Key u{std::byte{9}};
    for (int i = 0; i < times; ++i) {
        const X25519::Key next = function(k, u);
        u = k;
        k = next;
    }
    return hex(k);
}

TEST(X25519Test, RfcIterations) {
    EXPECT_EQ(iterate(1, X25519::multiply),
              "422c8e7a6227d7bca1350b3e2bb7279f7897b87bb6854b783c60e80311ae3079");
    // The other field representation is checked against this one below.
    EXPECT_EQ(iterate(1000, X25519::multiply),
              "684cf59ba83309552800ef566f2f4d3c1c3887c49360e3875f2eb94d99532c51");
}

// A minute or more: run with --gtest_also_run_disabled_tests.
TEST(X25519Test, DISABLED_RfcMillionIterations) {
    EXPECT_EQ(iterate(1000000, X25519::multiply),
              "7c3911e0ab2586fd864497297e575e6f3bc601c0883c30df5f4dd2d24f665424");
}

TEST(X25519Test, RfcDiffieHellman) {
    // RFC 7748 §6.1.
    const auto alice =
        unhex_array<32>("77076d0a7318a57d3c16c17251b26645df4c2f87ebc0992ab177fba51db92c2a");
    const auto bob =
        unhex_array<32>("5dab087e624a8a4b79e17f8b83800ee66f3bb1292618b6fd1c2f8b27ff88e0eb");
    const X25519::Key alice_public = X25519::public_key(alice);
    const X25519::Key bob_public = X25519::public_key(bob);
    EXPECT_EQ(hex(alice_public),
              "8520f0098930a754748b7ddcb43ef75a0dbf3a0d26381af4eba4a98eaa9b4e6a");
    EXPECT_EQ(hex(bob_public), "de9edb7d7b7dc1b4d35b61c2ece435373f8343c85b78674dadfc7e146f882b4f");
    const Result<X25519::Key> alice_shared = X25519::shared_secret(alice, bob_public);
    const Result<X25519::Key> bob_shared = X25519::shared_secret(bob, alice_public);
    ASSERT_TRUE(alice_shared.has_value());
    ASSERT_TRUE(bob_shared.has_value());
    EXPECT_EQ(hex(*alice_shared),
              "4a5d9d5ba4ce2de1728e3bf480350f25e07e21c947d19e3376f09b3c1e161742");
    EXPECT_EQ(*alice_shared, *bob_shared);
}

TEST(X25519Test, ClampingIsDoneForTheCaller) {
    auto key = unhex_array<32>("77076d0a7318a57d3c16c17251b26645df4c2f87ebc0992ab177fba51db92c2a");
    const X25519::Key expected = X25519::public_key(key);
    key[0] &= std::byte{248};
    key[31] &= std::byte{127};
    key[31] |= std::byte{64};
    EXPECT_EQ(X25519::public_key(key), expected);
}

struct WycheproofVector {
    int id;
    std::string_view private_key;
    std::string_view public_key;
    std::string_view shared;
};

constexpr WycheproofVector kWycheproof[] = {
#include "vectors/wycheproof_x25519.inc"
};

TEST(X25519Test, Wycheproof) {
    // Twists, small-order points, non-canonical encodings and edge cases of the arithmetic.
    // Every expected value is what RFC 7748 §5 computes (multiply() is one of the two field
    // representations); all-zero ones are small-order public keys, which shared_secret()
    // refuses.
    constexpr std::string_view kZero =
        "0000000000000000000000000000000000000000000000000000000000000000";
    int refused = 0;
    for (const WycheproofVector& v : kWycheproof) {
        const auto private_key = unhex_array<32>(v.private_key);
        const auto public_key = unhex_array<32>(v.public_key);
        EXPECT_EQ(hex(detail::x25519_radix51(private_key, public_key)), v.shared)
            << "tcId " << v.id;
        EXPECT_EQ(hex(detail::x25519_radix25(private_key, public_key)), v.shared)
            << "tcId " << v.id;
        const Result<X25519::Key> shared = X25519::shared_secret(private_key, public_key);
        if (v.shared == kZero) {
            ++refused;
            ASSERT_FALSE(shared.has_value()) << "tcId " << v.id;
            EXPECT_EQ(shared.error().code(), Errc::invalid_argument);
        } else {
            ASSERT_TRUE(shared.has_value()) << "tcId " << v.id;
            EXPECT_EQ(hex(*shared), v.shared) << "tcId " << v.id;
        }
    }
    EXPECT_GT(refused, 10);
}

TEST(X25519Test, FieldRepresentationsAgree) {
    // Random scalars with random u, and with u near the field's edges: 0, 1, p - 1, p, p + 1,
    // 2^255 - 1 (the top bit set as well, which is ignored).
    constexpr std::array<std::string_view, 6> kEdges{
        "0000000000000000000000000000000000000000000000000000000000000000",
        "0100000000000000000000000000000000000000000000000000000000000000",
        "ecffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff7f",
        "edffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff7f",
        "eeffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff7f",
        "ffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff",
    };
    Xoshiro256PlusPlus rng(20261217);
    for (int round = 0; round < 300; ++round) {
        std::array<std::byte, 32> scalar{};
        std::array<std::byte, 32> u{};
        fill_random(rng, std::span{scalar});
        if (round < static_cast<int>(kEdges.size())) {
            u = unhex_array<32>(kEdges[static_cast<std::size_t>(round)]);
        } else {
            fill_random(rng, std::span{u});
        }
        ASSERT_EQ(detail::x25519_radix51(scalar, u), detail::x25519_radix25(scalar, u))
            << "round " << round;
    }
}

TEST(X25519Test, KeyAgreementOnRandomKeys) {
    Xoshiro256PlusPlus rng(20261218);
    for (int round = 0; round < 20; ++round) {
        std::array<std::byte, 32> a{};
        std::array<std::byte, 32> b{};
        fill_random(rng, std::span{a});
        fill_random(rng, std::span{b});
        const Result<X25519::Key> ab = X25519::shared_secret(a, X25519::public_key(b));
        const Result<X25519::Key> ba = X25519::shared_secret(b, X25519::public_key(a));
        ASSERT_TRUE(ab.has_value() && ba.has_value());
        EXPECT_EQ(*ab, *ba);
    }
}

} // namespace
} // namespace degitx::crypto
