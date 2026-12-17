#include <degitx/core/random.hpp>
#include <degitx/crypto/poly1305.hpp>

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

struct MacVector {
    std::string_view key;
    std::string_view message;
    std::string_view tag;
};

// RFC 8439 A.3. Vectors 5 to 11 are the edge cases of the final reduction and of carries
// between limbs; checked against pyca/cryptography (OpenSSL) when they were extracted.
constexpr std::array<MacVector, 11> kRfcVectors{{
    {"0000000000000000000000000000000000000000000000000000000000000000",
     "0000000000000000000000000000000000000000000000000000000000000000"
     "0000000000000000000000000000000000000000000000000000000000000000",
     "00000000000000000000000000000000"},
    {"0000000000000000000000000000000036e5f6b5c5e06070f0efca96227a863e",
     "416e79207375626d697373696f6e20746f20746865204945544620696e74656e"
     "6465642062792074686520436f6e7472696275746f7220666f72207075626c69"
     "636174696f6e20617320616c6c206f722070617274206f6620616e2049455446"
     "20496e7465726e65742d4472616674206f722052464320616e6420616e792073"
     "746174656d656e74206d6164652077697468696e2074686520636f6e74657874"
     "206f6620616e204945544620616374697669747920697320636f6e7369646572"
     "656420616e20224945544620436f6e747269627574696f6e222e205375636820"
     "73746174656d656e747320696e636c756465206f72616c2073746174656d656e"
     "747320696e20494554462073657373696f6e732c2061732077656c6c20617320"
     "7772697474656e20616e6420656c656374726f6e696320636f6d6d756e696361"
     "74696f6e73206d61646520617420616e792074696d65206f7220706c6163652c"
     "207768696368206172652061646472657373656420746f",
     "36e5f6b5c5e06070f0efca96227a863e"},
    {"36e5f6b5c5e06070f0efca96227a863e00000000000000000000000000000000",
     "416e79207375626d697373696f6e20746f20746865204945544620696e74656e"
     "6465642062792074686520436f6e7472696275746f7220666f72207075626c69"
     "636174696f6e20617320616c6c206f722070617274206f6620616e2049455446"
     "20496e7465726e65742d4472616674206f722052464320616e6420616e792073"
     "746174656d656e74206d6164652077697468696e2074686520636f6e74657874"
     "206f6620616e204945544620616374697669747920697320636f6e7369646572"
     "656420616e20224945544620436f6e747269627574696f6e222e205375636820"
     "73746174656d656e747320696e636c756465206f72616c2073746174656d656e"
     "747320696e20494554462073657373696f6e732c2061732077656c6c20617320"
     "7772697474656e20616e6420656c656374726f6e696320636f6d6d756e696361"
     "74696f6e73206d61646520617420616e792074696d65206f7220706c6163652c"
     "207768696368206172652061646472657373656420746f",
     "f3477e7cd95417af89a6b8794c310cf0"},
    {"1c9240a5eb55d38af333888604f6b5f0473917c1402b80099dca5cbc207075c0",
     "2754776173206272696c6c69672c20616e642074686520736c6974687920746f"
     "7665730a446964206779726520616e642067696d626c6520696e207468652077"
     "6162653a0a416c6c206d696d737920776572652074686520626f726f676f7665"
     "732c0a416e6420746865206d6f6d65207261746873206f757467726162652e",
     "4541669a7eaaee61e708dc7cbcc5eb62"},
    {"0200000000000000000000000000000000000000000000000000000000000000",
     "ffffffffffffffffffffffffffffffff", "03000000000000000000000000000000"},
    {"02000000000000000000000000000000ffffffffffffffffffffffffffffffff",
     "02000000000000000000000000000000", "03000000000000000000000000000000"},
    {"0100000000000000000000000000000000000000000000000000000000000000",
     "fffffffffffffffffffffffffffffffff0ffffffffffffffffffffffffffffff"
     "11000000000000000000000000000000",
     "05000000000000000000000000000000"},
    {"0100000000000000000000000000000000000000000000000000000000000000",
     "fffffffffffffffffffffffffffffffffbfefefefefefefefefefefefefefefe"
     "01010101010101010101010101010101",
     "00000000000000000000000000000000"},
    {"0200000000000000000000000000000000000000000000000000000000000000",
     "fdffffffffffffffffffffffffffffff", "faffffffffffffffffffffffffffffff"},
    {"0100000000000000040000000000000000000000000000000000000000000000",
     "e33594d7505e43b900000000000000003394d7505e4379cd0100000000000000"
     "0000000000000000000000000000000001000000000000000000000000000000",
     "14000000000000005500000000000000"},
    {"0100000000000000040000000000000000000000000000000000000000000000",
     "e33594d7505e43b900000000000000003394d7505e4379cd0100000000000000"
     "00000000000000000000000000000000",
     "13000000000000000000000000000000"},
}};

TEST(Poly1305Test, RfcVectors) {
    for (std::size_t i = 0; i < kRfcVectors.size(); ++i) {
        const MacVector& v = kRfcVectors[i];
        const auto key = unhex_array<32>(v.key);
        const std::vector<std::byte> message = unhex(v.message);
        EXPECT_EQ(hex(Poly1305::compute(key, message)), v.tag) << "vector " << i + 1;
        EXPECT_EQ(hex(detail::poly1305_radix64(key, message)), v.tag) << "vector " << i + 1;
        EXPECT_EQ(hex(detail::poly1305_radix26(key, message)), v.tag) << "vector " << i + 1;
    }
}

TEST(Poly1305Test, RfcExample) {
    // RFC 8439 §2.5.2.
    const auto key =
        unhex_array<32>("85d6be7857556d337f4452fe42d506a80103808afb0db2fd4abff6af4149f51b");
    EXPECT_EQ(hex(Poly1305::compute(key, test::bytes("Cryptographic Forum Research Group"))),
              "a8061dc1305136c6c22b8baf0c0127a9");
}

TEST(Poly1305Test, AnySplitGivesTheSameTag) {
    const auto key =
        unhex_array<32>("85d6be7857556d337f4452fe42d506a80103808afb0db2fd4abff6af4149f51b");
    const std::vector<std::byte> message = pattern(200);
    const Poly1305::Tag whole = Poly1305::compute(key, message);
    Xoshiro256PlusPlus rng(20261217);
    for (int round = 0; round < 200; ++round) {
        Poly1305 mac(key);
        std::size_t done = 0;
        while (done < message.size()) {
            const auto take = static_cast<std::size_t>(
                uniform_below(rng, (std::min)(message.size() - done, std::size_t{40}) + 1));
            mac.update(std::span{message}.subspan(done, take));
            done += take;
        }
        ASSERT_EQ(mac.finish(), whole) << "round " << round;
    }
}

TEST(Poly1305Test, RadixImplementationsAgree) {
    // The 64-bit and 32-bit code on random keys and messages, including messages and keys of
    // all ones, which drive every limb to its largest value.
    Xoshiro256PlusPlus rng(20261217);
    for (int round = 0; round < 2000; ++round) {
        std::array<std::byte, 32> key{};
        fill_random(rng, std::span{key});
        std::vector<std::byte> message(static_cast<std::size_t>(uniform_below(rng, 100)));
        if (round % 4 == 0) {
            std::ranges::fill(message, std::byte{0xff});
            std::ranges::fill(std::span{key}.first(16), std::byte{0xff});
        } else {
            fill_random(rng, std::span{message});
        }
        ASSERT_EQ(detail::poly1305_radix64(key, message), detail::poly1305_radix26(key, message))
            << "round " << round;
    }
}

} // namespace
} // namespace degitx::crypto
