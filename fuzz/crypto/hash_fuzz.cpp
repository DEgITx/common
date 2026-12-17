// SHA-1/256/512, BLAKE2s/b, HMAC and HKDF on arbitrary input fed in arbitrary pieces: the digest
// never depends on how the input is split across update() calls, a keyed HMAC or BLAKE2 object
// gives the same tag for every message it is reused for, and HKDF accepts exactly the lengths it
// should. The SHA-1 and SHA-256 kernels in use (SHA-NI, ARMv8) agree with the portable ones from
// any state.

#include <degitx/core/assert.hpp>
#include <degitx/crypto/crypto.hpp>

#include <fuzz_target.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <vector>

namespace {

using degitx::crypto::Blake2b;
using degitx::crypto::Blake2s;
using degitx::crypto::hkdf;
using degitx::crypto::Hmac;
using degitx::crypto::Sha1;
using degitx::crypto::Sha256;
using degitx::crypto::Sha512;

// Piece sizes come from the input itself, so the fuzzer steers the split.
std::size_t piece_size(std::span<const std::byte> data, std::size_t index) {
    if (data.empty()) {
        return 1;
    }
    // Mostly small pieces (around block boundaries), sometimes several blocks at once.
    const auto selector = std::to_integer<std::size_t>(data[index % data.size()]);
    return selector < 200 ? selector : (selector - 199) * 61;
}

// Passes `message` to `update` in pieces sized by the bytes of `data` from `first_index` on.
template <class Update>
void feed_in_pieces(std::span<const std::byte> data, std::span<const std::byte> message,
                    std::size_t first_index, Update update) {
    std::size_t offset = 0;
    for (std::size_t index = first_index; offset < message.size(); ++index) {
        std::size_t n = std::min(piece_size(data, index), message.size() - offset);
        if (n == 0) {
            // An empty update must change nothing. A byte follows it, so an input of zero
            // bytes cannot stall the loop (it once did, and the fuzzer hung).
            update(message.subspan(offset, 0));
            n = 1;
        }
        update(message.subspan(offset, n));
        offset += n;
    }
}

template <class Hash>
void check_hash(std::span<const std::byte> data) {
    const auto expected = Hash::hash(data);
    Hash hash;
    feed_in_pieces(data, data, 0, [&](std::span<const std::byte> piece) { hash.update(piece); });
    DEGITX_CHECK(hash.finish() == expected);
    DEGITX_CHECK(hash.finish() == Hash::hash(std::span<const std::byte>{}));
}

template <class Hash>
void check_hmac(std::span<const std::byte> data) {
    // The first byte picks the key length (up to about two blocks); the rest is the message.
    const std::size_t key_size =
        data.empty() ? 0 : std::min(data.size(), std::to_integer<std::size_t>(data[0]));
    const std::span<const std::byte> key = data.first(key_size);
    const std::span<const std::byte> message = data.subspan(key_size);
    const auto expected = Hmac<Hash>::compute(key, message);

    Hmac<Hash> mac(key);
    for (int round = 0; round < 2; ++round) {
        feed_in_pieces(data, message, 1,
                       [&](std::span<const std::byte> piece) { mac.update(piece); });
        DEGITX_CHECK(mac.finish() == expected);
    }
}

// BLAKE2 keyed and with a shorter digest: the first byte picks the key length, the second the
// digest size; the rest is key, then message.
template <class Hash>
void check_keyed_blake2(std::span<const std::byte> data) {
    if (data.size() < 2) {
        return;
    }
    const std::size_t key_size = std::to_integer<std::size_t>(data[0]) % (Hash::kMaxKeySize + 1);
    const std::size_t digest_size = (std::to_integer<std::size_t>(data[1]) % Hash::kDigestSize) + 1;
    const std::span<const std::byte> rest = data.subspan(2);
    const std::span<const std::byte> key = rest.first(std::min(key_size, rest.size()));
    const std::span<const std::byte> message = rest.subspan(key.size());
    std::vector<std::byte> expected(digest_size);
    Hash one(key, digest_size);
    one.update(message);
    one.finish(expected);
    Hash mac(key, digest_size);
    std::vector<std::byte> actual(digest_size);
    for (int round = 0; round < 2; ++round) {
        feed_in_pieces(data, message, 2,
                       [&](std::span<const std::byte> piece) { mac.update(piece); });
        mac.finish(actual);
        DEGITX_CHECK(actual == expected);
    }
}

// The first bytes are the starting state, the whole blocks after them the message.
template <std::size_t N, class Compress, class Portable>
void check_kernel(std::span<const std::byte> data, Compress compress, Portable portable) {
    constexpr std::size_t kStateBytes = 4 * N;
    if (data.size() < kStateBytes) {
        return;
    }
    std::array<std::uint32_t, N> start{};
    std::memcpy(start.data(), data.data(), kStateBytes);
    const std::span<const std::byte> rest = data.subspan(kStateBytes);
    const std::span<const std::byte> blocks = rest.first(rest.size() - (rest.size() % 64));
    std::array<std::uint32_t, N> expected = start;
    portable(expected, blocks);
    std::array<std::uint32_t, N> actual = start;
    compress(actual, blocks);
    DEGITX_CHECK(actual == expected);
}

void check_hkdf(std::span<const std::byte> data) {
    if (data.size() < 2) {
        return;
    }
    constexpr std::size_t kMax = 255 * Sha256::kDigestSize;
    const std::size_t length =
        ((std::to_integer<std::size_t>(data[0]) << 8U) | std::to_integer<std::size_t>(data[1])) %
        (kMax + 64);
    std::vector<std::byte> out(length);
    const std::span<const std::byte> rest = data.subspan(2);
    const std::span<const std::byte> salt = rest.first(rest.size() / 3);
    const std::span<const std::byte> ikm = rest.subspan(salt.size(), rest.size() / 3);
    const std::span<const std::byte> info = rest.subspan(salt.size() + ikm.size());
    const degitx::Status status = hkdf<Sha256>(salt, ikm, info, out);
    DEGITX_CHECK(status.has_value() == (length <= kMax));
    if (status && length > 0) {
        // A shorter output is a prefix of a longer one.
        std::vector<std::byte> shorter(length / 2);
        DEGITX_CHECK(hkdf<Sha256>(salt, ikm, info, shorter).has_value());
        DEGITX_CHECK(std::equal(shorter.begin(), shorter.end(), out.begin()));
    }
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    const std::span<const std::byte> input = std::as_bytes(std::span{data, size});
    check_hash<Sha1>(input);
    check_hash<Sha256>(input);
    check_hash<Sha512>(input);
    check_hash<Blake2s>(input);
    check_hash<Blake2b>(input);
    check_keyed_blake2<Blake2s>(input);
    check_keyed_blake2<Blake2b>(input);
    check_hmac<Sha1>(input);
    check_hmac<Sha256>(input);
    check_hmac<Sha512>(input);
    check_hmac<Blake2s>(input);
    check_hkdf(input);
    check_kernel<5>(input, &degitx::crypto::detail::sha1_compress,
                    &degitx::crypto::detail::sha1_compress_portable);
    check_kernel<8>(input, &degitx::crypto::detail::sha256_compress,
                    &degitx::crypto::detail::sha256_compress_portable);
    return 0;
}
