// ChaCha20-Poly1305, written from RFC 8439 §2.6 and §2.8: the Poly1305 key is the first half of
// keystream block 0, the message is encrypted from block 1, and the tag covers
// aad | pad16 | ciphertext | pad16 | le64(aad length) | le64(ciphertext length).

#include <degitx/core/assert.hpp>
#include <degitx/core/endian.hpp>
#include <degitx/crypto/chacha20.hpp>
#include <degitx/crypto/chacha20_poly1305.hpp>
#include <degitx/crypto/memory.hpp>
#include <degitx/crypto/platform/aead_core.hpp>
#include <degitx/crypto/platform/chacha20_core.hpp>
#include <degitx/crypto/poly1305.hpp>

#include <cstring>
#include <functional>

namespace degitx::crypto {
namespace {

constexpr std::size_t kBlockSize = ChaCha20::kBlockSize;
// Keystream blocks 1 to 2^32 - 1 carry the message.
constexpr std::uint64_t kMaxMessage = ((std::uint64_t{1} << 32U) - 1) * kBlockSize;
// Messages up to this size get the Poly1305 key and their keystream from one 4-block call.
constexpr std::size_t kShort = 3 * kBlockSize;

// The key-dependent locals of one seal() or open(), wiped in one go.
struct Scratch {
    detail::ChaChaState state;
    // Block 0 (the Poly1305 key is its first half), then for a short message blocks 1 to 3;
    // for a long one, block 1's place holds the keystream of its last partial block.
    std::array<std::byte, 4 * kBlockSize> keystream;
};

std::span<const std::byte, Poly1305::kKeySize> mac_key(const Scratch& x) noexcept {
    return std::span{x.keystream}.first<Poly1305::kKeySize>();
}

// The Poly1305 key in x.keystream, and for a short message (`size` <= kShort) its keystream
// after it; x.state is left at block 1.
void start(Scratch& x, const std::array<std::byte, 32>& key, std::span<const std::byte, 12> nonce,
           std::size_t size) noexcept {
    detail::chacha20_init(x.state, key.data(), nonce.data(), 0);
    if (size <= kShort) {
        detail::chacha20_keystream_up_to_4(x.state, x.keystream.data(),
                                           1 + ((size + kBlockSize - 1) / kBlockSize));
    } else {
        detail::chacha20_keystream(x.state, x.keystream.data());
    }
    x.state[12] = 1;
}

void encrypt(Scratch& x, const std::byte* input, std::byte* output, std::size_t size) noexcept {
    if (size <= kShort) {
        for (std::size_t i = 0; i < size; ++i) {
            output[i] = input[i] ^ x.keystream[kBlockSize + i];
        }
        return;
    }
    const std::size_t blocks = size / kBlockSize;
    detail::chacha20_xor(x.state, input, output, blocks);
    if (const std::size_t tail = size % kBlockSize; tail != 0) {
        x.state[12] += static_cast<std::uint32_t>(blocks);
        std::byte* keystream = x.keystream.data() + kBlockSize;
        detail::chacha20_keystream(x.state, keystream);
        for (std::size_t i = 0; i < tail; ++i) {
            output[(blocks * kBlockSize) + i] = input[(blocks * kBlockSize) + i] ^ keystream[i];
        }
    }
}

// The two spans are the same memory or none of it is shared. Only asserted, so unused in release
// builds.
[[maybe_unused]] bool same_or_disjoint(std::span<const std::byte> a,
                                       std::span<const std::byte> b) noexcept {
    if (a.empty() || b.empty() || a.data() == b.data()) {
        return true;
    }
    const std::less<> before;
    return !before(a.data(), b.data() + b.size()) || !before(b.data(), a.data() + a.size());
}

} // namespace

ChaCha20Poly1305::ChaCha20Poly1305(std::span<const std::byte, kKeySize> key) noexcept {
    std::memcpy(key_.data(), key.data(), kKeySize);
}

ChaCha20Poly1305::~ChaCha20Poly1305() {
    secure_zero(key_);
}

void ChaCha20Poly1305::seal(std::span<const std::byte, kNonceSize> nonce,
                            std::span<const std::byte> aad, std::span<const std::byte> plaintext,
                            std::span<std::byte> output) const noexcept {
    DEGITX_ASSERT(output.size() == plaintext.size() + kTagSize);
    DEGITX_ASSERT(same_or_disjoint(plaintext, output) && same_or_disjoint(aad, output));
    const std::size_t size = plaintext.size();
    DEGITX_CHECK(static_cast<std::uint64_t>(size) <= kMaxMessage);
    Scratch x; // NOLINT(cppcoreguidelines-pro-type-member-init): set by start
    start(x, key_, nonce, size);
    encrypt(x, plaintext.data(), output.data(), size);
    const Poly1305::Tag tag = detail::poly1305_aead_tag(mac_key(x), aad, output.first(size));
    std::memcpy(output.data() + size, tag.data(), kTagSize);
    secure_zero_object(x);
}

bool ChaCha20Poly1305::open(std::span<const std::byte, kNonceSize> nonce,
                            std::span<const std::byte> aad, std::span<const std::byte> ciphertext,
                            std::span<std::byte> output) const noexcept {
    if (ciphertext.size() < kTagSize) {
        return false;
    }
    const std::size_t size = ciphertext.size() - kTagSize;
    DEGITX_ASSERT(output.size() == size);
    DEGITX_ASSERT(same_or_disjoint(ciphertext, output) && same_or_disjoint(aad, output));
    if (static_cast<std::uint64_t>(size) > kMaxMessage) {
        return false; // could not have been sealed
    }
    Scratch x; // NOLINT(cppcoreguidelines-pro-type-member-init): set by start
    start(x, key_, nonce, size);
    const Poly1305::Tag expected =
        detail::poly1305_aead_tag(mac_key(x), aad, ciphertext.first(size));
    const bool authentic = constant_time_equal(expected, ciphertext.subspan(size));
    if (authentic) {
        encrypt(x, ciphertext.data(), output.data(), size);
    }
    secure_zero_object(x);
    return authentic;
}

} // namespace degitx::crypto
