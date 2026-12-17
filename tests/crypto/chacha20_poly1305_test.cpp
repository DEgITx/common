#include <degitx/core/random.hpp>
#include <degitx/crypto/chacha20.hpp>
#include <degitx/crypto/chacha20_poly1305.hpp>

#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <span>
#include <string_view>
#include <vector>

#include "helpers.hpp"

namespace degitx::crypto {
namespace {

using test::hex;
using test::pattern;
using test::unhex;
using test::unhex_array;

std::vector<std::byte> seal(const ChaCha20Poly1305& aead, std::span<const std::byte, 12> nonce,
                            std::span<const std::byte> aad, std::span<const std::byte> plaintext) {
    std::vector<std::byte> out(plaintext.size() + ChaCha20Poly1305::kTagSize);
    aead.seal(nonce, aad, plaintext, out);
    return out;
}

TEST(ChaCha20Poly1305Test, RfcSunscreenExample) {
    // RFC 8439 §2.8.2.
    std::array<std::byte, 32> key{};
    for (std::size_t i = 0; i < key.size(); ++i) {
        key[i] = static_cast<std::byte>(0x80 + i);
    }
    const auto nonce = unhex_array<12>("070000004041424344454647");
    const std::vector<std::byte> aad = unhex("50515253c0c1c2c3c4c5c6c7");
    const std::string_view text = "Ladies and Gentlemen of the class of '99: If I could offer you "
                                  "only one tip for the future, sunscreen would be it.";
    const ChaCha20Poly1305 aead(key);
    const std::vector<std::byte> sealed = seal(aead, nonce, aad, test::bytes(text));
    EXPECT_EQ(hex(sealed), "d31a8d34648e60db7b86afbc53ef7ec2a4aded51296e08fea9e2b5a736ee62d6"
                           "3dbea45e8ca9671282fafb69da92728b1a71de0a9e060b2905d6a5b67ecd3b36"
                           "92ddbd7f2d778b8c9803aee328091b58fab324e4fad675945585808b4831d7bc"
                           "3ff4def08e4b7a9de576d26586cec64b6116"
                           "1ae10b594f09e26a7e902ecbd0600691");
    std::vector<std::byte> opened(text.size());
    ASSERT_TRUE(aead.open(nonce, aad, sealed, opened));
    EXPECT_EQ(hex(opened), hex(test::bytes(text)));
}

TEST(ChaCha20Poly1305Test, RfcDecryption) {
    // RFC 8439 A.5.
    const auto key =
        unhex_array<32>("1c9240a5eb55d38af333888604f6b5f0473917c1402b80099dca5cbc207075c0");
    const auto nonce = unhex_array<12>("000000000102030405060708");
    const std::vector<std::byte> aad = unhex("f33388860000000000004e91");
    std::vector<std::byte> sealed =
        unhex("64a0861575861af460f062c79be643bd5e805cfd345cf389f108670ac76c8cb2"
              "4c6cfc18755d43eea09ee94e382d26b0bdb7b73c321b0100d4f03b7f355894cf"
              "332f830e710b97ce98c8a84abd0b948114ad176e008d33bd60f982b1ff37c855"
              "9797a06ef4f0ef61c186324e2b3506383606907b6a7c02b0f9f6157b53c867e4"
              "b9166c767b804d46a59b5216cde7a4e99040c5a40433225ee282a1b0a06c523e"
              "af4534d7f83fa1155b0047718cbc546a0d072b04b3564eea1b422273f548271a"
              "0bb2316053fa76991955ebd63159434ecebb4e466dae5a1073a6727627097a10"
              "49e617d91d361094fa68f0ff77987130305beaba2eda04df997b714d6c6f2c29"
              "a6ad5cb4022b02709b");
    const std::vector<std::byte> tag = unhex("eead9d67890cbb22392336fea1851f38");
    sealed.insert(sealed.end(), tag.begin(), tag.end());
    std::vector<std::byte> opened(sealed.size() - ChaCha20Poly1305::kTagSize);
    const ChaCha20Poly1305 aead(key);
    ASSERT_TRUE(aead.open(nonce, aad, sealed, opened));
    EXPECT_EQ(hex(opened), "496e7465726e65742d4472616674732061726520647261667420646f63756d65"
                           "6e74732076616c696420666f722061206d6178696d756d206f6620736978206d"
                           "6f6e74687320616e64206d617920626520757064617465642c207265706c6163"
                           "65642c206f72206f62736f6c65746564206279206f7468657220646f63756d65"
                           "6e747320617420616e792074696d652e20497420697320696e617070726f7072"
                           "6961746520746f2075736520496e7465726e65742d4472616674732061732072"
                           "65666572656e6365206d6174657269616c206f7220746f206369746520746865"
                           "6d206f74686572207468616e206173202fe2809c776f726b20696e2070726f67"
                           "726573732e2fe2809d");
}

TEST(ChaCha20Poly1305Test, RfcPoly1305KeyGeneration) {
    // RFC 8439 A.4: the one-time key is the start of keystream block 0.
    struct Vector {
        std::string_view key;
        std::string_view nonce;
        std::string_view one_time_key;
    };
    constexpr std::array<Vector, 3> kVectors{{
        {"0000000000000000000000000000000000000000000000000000000000000000",
         "000000000000000000000000",
         "76b8e0ada0f13d90405d6ae55386bd28bdd219b8a08ded1aa836efcc8b770dc7"},
        {"0000000000000000000000000000000000000000000000000000000000000001",
         "000000000000000000000002",
         "ecfa254f845f647473d3cb140da9e87606cb33066c447b87bc2666dde3fbb739"},
        {"1c9240a5eb55d38af333888604f6b5f0473917c1402b80099dca5cbc207075c0",
         "000000000000000000000002",
         "965e3bc6f9ec7ed9560808f4d229f94b137ff275ca9b3fcbdd59deaad23310ae"},
    }};
    for (const Vector& v : kVectors) {
        std::vector<std::byte> block(32);
        ChaCha20(unhex_array<32>(v.key), unhex_array<12>(v.nonce), 0).apply(block);
        EXPECT_EQ(hex(block), v.one_time_key);
    }
}

struct WycheproofVector {
    int id;
    std::string_view key;
    std::string_view nonce;
    std::string_view aad;
    std::string_view plaintext;
    std::string_view ciphertext;
    std::string_view tag;
    bool valid;
};

constexpr WycheproofVector kWycheproof[] = {
#include "vectors/wycheproof_chacha20_poly1305.inc"
};

TEST(ChaCha20Poly1305Test, Wycheproof) {
    int valid = 0;
    for (const WycheproofVector& v : kWycheproof) {
        const ChaCha20Poly1305 aead(unhex_array<32>(v.key));
        const auto nonce = unhex_array<12>(v.nonce);
        const std::vector<std::byte> aad = unhex(v.aad);
        std::vector<std::byte> sealed = unhex(v.ciphertext);
        const std::vector<std::byte> tag = unhex(v.tag);
        sealed.insert(sealed.end(), tag.begin(), tag.end());
        std::vector<std::byte> opened(sealed.size() - ChaCha20Poly1305::kTagSize);
        if (v.valid) {
            ++valid;
            EXPECT_EQ(hex(seal(aead, nonce, aad, unhex(v.plaintext))), hex(sealed))
                << "tcId " << v.id;
            ASSERT_TRUE(aead.open(nonce, aad, sealed, opened)) << "tcId " << v.id;
            EXPECT_EQ(hex(opened), v.plaintext) << "tcId " << v.id;
        } else {
            EXPECT_FALSE(aead.open(nonce, aad, sealed, opened)) << "tcId " << v.id;
        }
    }
    EXPECT_GT(valid, 200); // the table was included
}

TEST(ChaCha20Poly1305Test, ShortAndLongMessagesAgreeWithOpenSsl) {
    // Up to three blocks the keystream comes from one 4-block call together with the Poly1305
    // key, above from the bulk kernel: both sides of the boundary, against pyca/cryptography.
    std::array<std::byte, 32> key{};
    for (std::size_t i = 0; i < key.size(); ++i) {
        key[i] = static_cast<std::byte>(i);
    }
    const std::array<std::byte, 12> nonce{};
    const ChaCha20Poly1305 aead(key);
    const struct {
        std::size_t size;
        std::string_view tag;
    } kCases[] = {
        {1, "6fc46f282e3afecf5a8f236a759a8492"},   {64, "3ebb91de9dad8f0aae0ffe072bf2387f"},
        {191, "8c13d13cdb21f099bacfcf361882228d"}, {192, "a70b08417b3262ba4b5951eee91a652a"},
        {193, "d60d8940d535250d14bfa97a26520f92"}, {250, "ab3fbf708977ce1abb321b9e0a3c26f6"},
    };
    for (const auto& c : kCases) {
        std::vector<std::byte> message(c.size);
        for (std::size_t i = 0; i < message.size(); ++i) {
            message[i] = static_cast<std::byte>((i * 7) & 0xffU);
        }
        const std::vector<std::byte> sealed = seal(aead, nonce, test::bytes("hdr"), message);
        EXPECT_EQ(hex(std::span{sealed}.last(16)), c.tag) << c.size;
        std::vector<std::byte> opened(c.size);
        ASSERT_TRUE(aead.open(nonce, test::bytes("hdr"), sealed, opened)) << c.size;
        EXPECT_EQ(opened, message) << c.size;
    }
}

TEST(ChaCha20Poly1305Test, InPlace) {
    const auto key =
        unhex_array<32>("1c9240a5eb55d38af333888604f6b5f0473917c1402b80099dca5cbc207075c0");
    const auto nonce = unhex_array<12>("000000000102030405060708");
    const std::vector<std::byte> aad = unhex("f33388860000000000004e91");
    const ChaCha20Poly1305 aead(key);
    for (const std::size_t size :
         std::array<std::size_t, 12>{0, 1, 63, 64, 65, 128, 191, 192, 193, 256, 1000, 4096}) {
        const std::vector<std::byte> message = pattern(size);
        const std::vector<std::byte> expected = seal(aead, nonce, aad, message);
        std::vector<std::byte> buffer = message;
        buffer.resize(size + ChaCha20Poly1305::kTagSize);
        aead.seal(nonce, aad, std::span{buffer}.first(size), buffer);
        ASSERT_EQ(buffer, expected) << size;
        ASSERT_TRUE(aead.open(nonce, aad, buffer, std::span{buffer}.first(size))) << size;
        EXPECT_EQ(std::vector(buffer.begin(), buffer.begin() + static_cast<std::ptrdiff_t>(size)),
                  message)
            << size;
    }
}

TEST(ChaCha20Poly1305Test, AnyChangeIsRejectedAndNothingIsWritten) {
    const auto key =
        unhex_array<32>("808182838485868788898a8b8c8d8e8f909192939495969798999a9b9c9d9e9f");
    const auto nonce = unhex_array<12>("070000004041424344454647");
    const std::vector<std::byte> aad = unhex("50515253c0c1c2c3c4c5c6c7");
    const ChaCha20Poly1305 aead(key);
    const std::vector<std::byte> sealed = seal(aead, nonce, aad, pattern(100));
    const std::vector<std::byte> untouched(100, std::byte{0xa5});
    for (std::size_t i = 0; i < sealed.size(); ++i) {
        for (const unsigned bit : {0U, 7U}) {
            std::vector<std::byte> forged = sealed;
            forged[i] ^= static_cast<std::byte>(1U << bit);
            std::vector<std::byte> out = untouched;
            ASSERT_FALSE(aead.open(nonce, aad, forged, out)) << "byte " << i;
            ASSERT_EQ(out, untouched) << "byte " << i;
        }
    }
    std::vector<std::byte> out(100);
    std::vector<std::byte> other_aad = aad;
    other_aad[0] ^= std::byte{1};
    EXPECT_FALSE(aead.open(nonce, other_aad, sealed, out));
    auto other_nonce = nonce;
    other_nonce[11] ^= std::byte{1};
    EXPECT_FALSE(aead.open(other_nonce, aad, sealed, out));
    auto other_key = key;
    other_key[0] ^= std::byte{1};
    const ChaCha20Poly1305 other(other_key);
    EXPECT_FALSE(other.open(nonce, aad, sealed, out));
    EXPECT_TRUE(aead.open(nonce, aad, sealed, out));
}

TEST(ChaCha20Poly1305Test, ShorterThanATagIsRejected) {
    const std::array<std::byte, 32> key{};
    const std::array<std::byte, 12> nonce{};
    const ChaCha20Poly1305 aead(key);
    for (std::size_t size = 0; size < ChaCha20Poly1305::kTagSize; ++size) {
        const std::vector<std::byte> sealed(size);
        EXPECT_FALSE(aead.open(nonce, {}, sealed, {})) << size;
    }
    // An empty message is a tag alone, and authentic.
    const std::vector<std::byte> empty = seal(aead, nonce, {}, {});
    EXPECT_EQ(empty.size(), ChaCha20Poly1305::kTagSize);
    EXPECT_TRUE(aead.open(nonce, {}, empty, {}));
}

} // namespace
} // namespace degitx::crypto
