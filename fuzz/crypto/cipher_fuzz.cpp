// ChaCha20, Poly1305, ChaCha20-Poly1305 and X25519 on arbitrary input:
//   - the ChaCha20 vector kernel in use (AVX2, SSE2, NEON) agrees with the portable code from
//     any state, counters near the 32-bit wrap included, and any split of a message gives the
//     same ciphertext;
//   - the two Poly1305 implementations (64-bit and 32-bit arithmetic) agree on any key and
//     message, and the incremental tag is the one-shot tag;
//   - a sealed message opens to itself, and changing any byte of it is rejected with nothing
//     written;
//   - the two X25519 field representations agree on any scalar and point.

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

namespace crypto = degitx::crypto;

// The input split into a fixed-size prefix and the rest; empty when it is too short.
template <std::size_t N>
bool take(std::span<const std::byte>& data, std::array<std::byte, N>& out) {
    if (data.size() < N) {
        return false;
    }
    std::memcpy(out.data(), data.data(), N);
    data = data.subspan(N);
    return true;
}

void check_chacha20_kernel(std::span<const std::byte> data) {
    std::array<std::byte, 64> raw{};
    if (!take(data, raw)) {
        return;
    }
    std::array<std::uint32_t, 16> state{};
    std::memcpy(state.data(), raw.data(), raw.size());
    const std::span<const std::byte> blocks = data.first(data.size() - (data.size() % 64));
    std::vector<std::byte> expected(blocks.size());
    std::vector<std::byte> actual(blocks.size());
    crypto::detail::chacha20_xor_blocks_portable(state, blocks, expected);
    crypto::detail::chacha20_xor_blocks(state, blocks, actual);
    DEGITX_CHECK(actual == expected);
}

void check_chacha20_split(std::span<const std::byte> data) {
    std::array<std::byte, 32> key{};
    std::array<std::byte, 12> nonce{};
    std::array<std::byte, 1> split{};
    if (!take(data, key) || !take(data, nonce) || !take(data, split)) {
        return;
    }
    std::vector<std::byte> whole(data.size());
    crypto::ChaCha20(key, nonce, 1).apply(data, whole);
    std::vector<std::byte> pieces(data.size());
    crypto::ChaCha20 cipher(key, nonce, 1);
    const std::size_t step = std::to_integer<std::size_t>(split[0]) + 1;
    for (std::size_t offset = 0; offset < data.size(); offset += step) {
        const std::size_t n = std::min(step, data.size() - offset);
        cipher.apply(data.subspan(offset, n), std::span{pieces}.subspan(offset, n));
    }
    DEGITX_CHECK(pieces == whole);
}

void check_poly1305(std::span<const std::byte> data) {
    std::array<std::byte, 32> key{};
    std::array<std::byte, 1> split{};
    if (!take(data, key) || !take(data, split)) {
        return;
    }
    const crypto::Poly1305::Tag expected = crypto::detail::poly1305_radix64(key, data);
    DEGITX_CHECK(crypto::detail::poly1305_radix26(key, data) == expected);
    crypto::Poly1305 mac(key);
    const std::size_t step = std::to_integer<std::size_t>(split[0]) + 1;
    for (std::size_t offset = 0; offset < data.size(); offset += step) {
        mac.update(data.subspan(offset, std::min(step, data.size() - offset)));
    }
    DEGITX_CHECK(mac.finish() == expected);
}

void check_aead(std::span<const std::byte> data) {
    std::array<std::byte, 32> key{};
    std::array<std::byte, 12> nonce{};
    std::array<std::byte, 2> layout{};
    if (!take(data, key) || !take(data, nonce) || !take(data, layout)) {
        return;
    }
    const std::size_t aad_size = std::min(std::to_integer<std::size_t>(layout[0]), data.size());
    const std::span<const std::byte> aad = data.first(aad_size);
    const std::span<const std::byte> message = data.subspan(aad_size);
    const crypto::ChaCha20Poly1305 aead(key);

    std::vector<std::byte> sealed(message.size() + crypto::ChaCha20Poly1305::kTagSize);
    aead.seal(nonce, aad, message, sealed);
    std::vector<std::byte> opened(message.size());
    DEGITX_CHECK(aead.open(nonce, aad, sealed, opened));
    DEGITX_CHECK(std::ranges::equal(opened, message));

    // In place gives the same bytes.
    std::vector<std::byte> buffer(message.begin(), message.end());
    buffer.resize(sealed.size());
    aead.seal(nonce, aad, std::span{buffer}.first(message.size()), buffer);
    DEGITX_CHECK(buffer == sealed);

    // One changed byte, at a position the input picks, is rejected and nothing is written.
    const std::size_t position = std::to_integer<std::size_t>(layout[1]) * 131 % sealed.size();
    sealed[position] ^= std::byte{0x01};
    std::vector<std::byte> untouched(message.size(), std::byte{0x5a});
    DEGITX_CHECK(!aead.open(nonce, aad, sealed, untouched));
    DEGITX_CHECK(std::ranges::all_of(untouched, [](std::byte b) { return b == std::byte{0x5a}; }));
}

void check_x25519(std::span<const std::byte> data) {
    std::array<std::byte, 32> scalar{};
    std::array<std::byte, 32> point{};
    if (!take(data, scalar) || !take(data, point)) {
        return;
    }
    DEGITX_CHECK(crypto::detail::x25519_radix51(scalar, point) ==
                 crypto::detail::x25519_radix25(scalar, point));
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    const std::span<const std::byte> input = std::as_bytes(std::span{data, size});
    check_chacha20_kernel(input);
    check_chacha20_split(input);
    check_poly1305(input);
    check_aead(input);
    check_x25519(input);
    return 0;
}
