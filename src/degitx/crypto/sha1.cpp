// SHA-1, written from FIPS 180-4 §6.1.

#include <degitx/core/endian.hpp>
#include <degitx/crypto/detail/block_hash.hpp>
#include <degitx/crypto/sha1.hpp>

#include <bit>

namespace degitx::crypto {
namespace {

// The 80 rounds run in four phases of 20 with their own function and constant.
template <int Phase>
inline std::uint32_t mix(std::uint32_t b, std::uint32_t c, std::uint32_t d) noexcept {
    if constexpr (Phase == 0) {
        return d ^ (b & (c ^ d)); // choose
    } else if constexpr (Phase == 2) {
        return (b & c) | (d & (b | c)); // majority
    } else {
        return b ^ c ^ d; // parity
    }
}

constexpr std::array<std::uint32_t, 4> kPhaseConstants{0x5a827999, 0x6ed9eba1, 0x8f1bbcdc,
                                                       0xca62c1d6};

// One round. Instead of shifting five variables, callers rotate the argument order: after
// step(a, b, c, d, e), the next round is step(e, a, b, c, d).
template <int Phase>
inline void step(std::uint32_t a, std::uint32_t& b, std::uint32_t c, std::uint32_t d,
                 std::uint32_t& e, std::uint32_t word) noexcept {
    e += std::rotl(a, 5) + mix<Phase>(b, c, d) + kPhaseConstants[Phase] + word;
    b = std::rotl(b, 30);
}

// The message schedule is kept as a ring of 16 words, extended as the rounds need it.
inline std::uint32_t word(std::array<std::uint32_t, 16>& w, std::size_t t) noexcept {
    if (t >= 16) {
        w[t & 15U] =
            std::rotl(w[(t - 3) & 15U] ^ w[(t - 8) & 15U] ^ w[(t - 14) & 15U] ^ w[t & 15U], 1);
    }
    return w[t & 15U];
}

template <int Phase>
inline void phase(std::array<std::uint32_t, 16>& w, std::uint32_t& a, std::uint32_t& b,
                  std::uint32_t& c, std::uint32_t& d, std::uint32_t& e) noexcept {
    constexpr std::size_t kFirst = static_cast<std::size_t>(Phase) * 20;
    for (std::size_t t = kFirst; t < kFirst + 20; t += 5) {
        step<Phase>(a, b, c, d, e, word(w, t));
        step<Phase>(e, a, b, c, d, word(w, t + 1));
        step<Phase>(d, e, a, b, c, word(w, t + 2));
        step<Phase>(c, d, e, a, b, word(w, t + 3));
        step<Phase>(b, c, d, e, a, word(w, t + 4));
    }
}

void compress(std::array<std::uint32_t, 5>& state, const std::byte* blocks,
              std::size_t count) noexcept {
    for (; count != 0; --count, blocks += Sha1::kBlockSize) {
        std::array<std::uint32_t, 16> w; // NOLINT(cppcoreguidelines-pro-type-member-init)
        for (std::size_t i = 0; i < w.size(); ++i) {
            w[i] = load_be<std::uint32_t>(blocks + (4 * i));
        }
        std::uint32_t a = state[0];
        std::uint32_t b = state[1];
        std::uint32_t c = state[2];
        std::uint32_t d = state[3];
        std::uint32_t e = state[4];
        phase<0>(w, a, b, c, d, e);
        phase<1>(w, a, b, c, d, e);
        phase<2>(w, a, b, c, d, e);
        phase<3>(w, a, b, c, d, e);
        state[0] += a;
        state[1] += b;
        state[2] += c;
        state[3] += d;
        state[4] += e;
    }
}

} // namespace

void Sha1::update(std::span<const std::byte> data) noexcept {
    detail::absorb(
        buffer_, buffered_, length_, data,
        [this](const std::byte* blocks, std::size_t count) { compress(state_, blocks, count); });
}

Sha1::Digest Sha1::finish() noexcept {
    detail::pad_and_finish<kBlockSize, 8>(
        buffer_, buffered_, length_,
        [this](const std::byte* blocks, std::size_t count) { compress(state_, blocks, count); });
    Digest digest; // NOLINT(cppcoreguidelines-pro-type-member-init)
    for (std::size_t i = 0; i < state_.size(); ++i) {
        store_be(digest.data() + (4 * i), state_[i]);
    }
    reset();
    return digest;
}

Sha1::Digest Sha1::hash(std::span<const std::byte> data) noexcept {
    Sha1 hasher;
    hasher.update(data);
    return hasher.finish();
}

} // namespace degitx::crypto
