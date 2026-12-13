// HKDF: RFC 5869 appendix A, the output limit, and extract/expand against the one-call form.

#include <degitx/crypto/hkdf.hpp>
#include <degitx/crypto/sha1.hpp>
#include <degitx/crypto/sha256.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <span>
#include <string_view>
#include <vector>

#include "crypto/helpers.hpp"

namespace degitx::crypto {
namespace {

using test::bytes;
using test::hex;
using test::repeated;
using test::unhex;

struct Rfc5869Case {
    std::string_view ikm;
    std::string_view salt;
    std::string_view info;
    std::size_t length;
    std::string_view prk;
    std::string_view okm;
};

template <class Hash>
void check(const Rfc5869Case& test_case) {
    const std::vector<std::byte> ikm = unhex(test_case.ikm);
    const std::vector<std::byte> salt = unhex(test_case.salt);
    const std::vector<std::byte> info = unhex(test_case.info);

    const auto prk = hkdf_extract<Hash>(salt, ikm);
    EXPECT_EQ(hex(prk), test_case.prk);

    std::vector<std::byte> okm(test_case.length);
    ASSERT_TRUE(hkdf_expand<Hash>(prk, info, okm).has_value());
    EXPECT_EQ(hex(okm), test_case.okm);

    std::vector<std::byte> one_call(test_case.length);
    ASSERT_TRUE(hkdf<Hash>(salt, ikm, info, one_call).has_value());
    EXPECT_EQ(one_call, okm);
}

TEST(HkdfTest, Rfc5869Sha256) {
    // A.1: basic.
    check<Sha256>({
        .ikm = "0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b",
        .salt = "000102030405060708090a0b0c",
        .info = "f0f1f2f3f4f5f6f7f8f9",
        .length = 42,
        .prk = "077709362c2e32df0ddc3f0dc47bba6390b6c73bb50f9c3122ec844ad7c2b3e5",
        .okm = "3cb25f25faacd57a90434f64d0362f2a2d2d0a90cf1a5a4c5db02d56ecc4c5bf34007208d5b88718"
               "5865",
    });
    // A.2: longer inputs and outputs.
    check<Sha256>({
        .ikm = "000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f"
               "202122232425262728292a2b2c2d2e2f303132333435363738393a3b3c3d3e3f"
               "404142434445464748494a4b4c4d4e4f",
        .salt = "606162636465666768696a6b6c6d6e6f707172737475767778797a7b7c7d7e7f"
                "808182838485868788898a8b8c8d8e8f909192939495969798999a9b9c9d9e9f"
                "a0a1a2a3a4a5a6a7a8a9aaabacadaeaf",
        .info = "b0b1b2b3b4b5b6b7b8b9babbbcbdbebfc0c1c2c3c4c5c6c7c8c9cacbcccdcecf"
                "d0d1d2d3d4d5d6d7d8d9dadbdcdddedfe0e1e2e3e4e5e6e7e8e9eaebecedeeef"
                "f0f1f2f3f4f5f6f7f8f9fafbfcfdfeff",
        .length = 82,
        .prk = "06a6b88c5853361a06104c9ceb35b45cef760014904671014a193f40c15fc244",
        .okm = "b11e398dc80327a1c8e7f78c596a49344f012eda2d4efad8a050cc4c19afa97c"
               "59045a99cac7827271cb41c65e590e09da3275600c2f09b8367793a9aca3db71"
               "cc30c58179ec3e87c14c01d5c1f3434f1d87",
    });
    // A.3: empty salt and info.
    check<Sha256>({
        .ikm = "0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b",
        .salt = "",
        .info = "",
        .length = 42,
        .prk = "19ef24a32c717b167f33a91d6f648bdf96596776afdb6377ac434c1c293ccb04",
        .okm = "8da4e775a563c18f715f802a063c5a31b8a11f5c5ee1879ec3454e5f3c738d2d9d201395faa4b61a"
               "96c8",
    });
}

TEST(HkdfTest, Rfc5869Sha1) {
    // A.4: basic.
    check<Sha1>({
        .ikm = "0b0b0b0b0b0b0b0b0b0b0b",
        .salt = "000102030405060708090a0b0c",
        .info = "f0f1f2f3f4f5f6f7f8f9",
        .length = 42,
        .prk = "9b6c18c432a7bf8f0e71c8eb88f4b30baa2ba243",
        .okm = "085a01ea1b10f36933068b56efa5ad81a4f14b822f5b091568a9cdd4f155fda2c22e422478d305f3"
               "f896",
    });
    // A.7: no salt, so HashLen zeros.
    check<Sha1>({
        .ikm = "0c0c0c0c0c0c0c0c0c0c0c0c0c0c0c0c0c0c0c0c0c0c",
        .salt = "",
        .info = "",
        .length = 42,
        .prk = "2adccada18779e7c2077ad2eb19d3f3e731385dd",
        .okm = "2c91117204d745f3500d636a62f64f0ab3bae548aa53d423b0d1f27ebba6f5e5673a081d70cce7ac"
               "fc48",
    });
}

TEST(HkdfTest, EmptySaltEqualsHashLenZeros) {
    const std::vector<std::byte> ikm = repeated(22, 0x0b);
    EXPECT_EQ(hkdf_extract<Sha256>({}, ikm), hkdf_extract<Sha256>(repeated(32, 0), ikm));
}

TEST(HkdfTest, LongestOutput) {
    // 255 * HashLen bytes is the maximum; Python computed the hash of the whole output.
    std::vector<std::byte> okm(255 * Sha256::kDigestSize);
    ASSERT_TRUE(hkdf<Sha256>(bytes("salt"), bytes("ikm"), bytes("info"), okm).has_value());
    EXPECT_EQ(hex(Sha256::hash(okm)),
              "e3963f0e8b66c425fb6879cf9bdaf9aac0ffdbac3093b9857871bb35b0056dce");
}

TEST(HkdfTest, LongerOutputIsRejectedAndUntouched) {
    std::vector<std::byte> okm((255 * Sha256::kDigestSize) + 1, std::byte{0x5a});
    const Status status = hkdf<Sha256>(bytes("salt"), bytes("ikm"), bytes("info"), okm);
    ASSERT_FALSE(status.has_value());
    EXPECT_EQ(status.error().code(), Errc::invalid_argument);
    EXPECT_EQ(okm, std::vector<std::byte>(okm.size(), std::byte{0x5a}));
}

TEST(HkdfTest, EmptyOutputIsValid) {
    EXPECT_TRUE(hkdf<Sha256>(bytes("salt"), bytes("ikm"), bytes("info"), {}).has_value());
}

TEST(HkdfTest, ShorterOutputIsAPrefix) {
    std::vector<std::byte> full(100);
    std::vector<std::byte> part(33);
    ASSERT_TRUE(hkdf<Sha256>(bytes("s"), bytes("k"), bytes("i"), full).has_value());
    ASSERT_TRUE(hkdf<Sha256>(bytes("s"), bytes("k"), bytes("i"), part).has_value());
    EXPECT_TRUE(std::equal(part.begin(), part.end(), full.begin()));
}

} // namespace
} // namespace degitx::crypto
