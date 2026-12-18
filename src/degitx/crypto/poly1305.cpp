// Poly1305, written from RFC 8439 §2.5. On x64 the accumulator is two 64-bit words and a few
// bits, multiplied with 64 x 64 -> 128 multiplies; elsewhere it is five 26-bit limbs,
// small enough that 32 x 32 -> 64 products and their sums fit. Reduction modulo p = 2^130 - 5
// folds what overflows bit 130 back in times 5 (2^130 = 5 mod p). No branch and no memory access
// depends on the key or the message.

#include <degitx/core/assert.hpp>
#include <degitx/core/compiler.hpp>
#include <degitx/core/detail/int128.hpp>
#include <degitx/core/endian.hpp>
#include <degitx/core/platform.hpp>
#include <degitx/crypto/memory.hpp>
#include <degitx/crypto/platform/aead_core.hpp>
#include <degitx/crypto/platform/uint128.hpp>
#include <degitx/crypto/poly1305.hpp>

#include <algorithm>
#include <cstring>

namespace degitx::crypto {
namespace {

using Limbs = std::array<std::uint64_t, 5>;
using Pad = std::array<std::uint64_t, 2>;

// --- Two 64-bit words and a few bits (x64) ---------------------------------------------------

// h = h0 + h1 2^64 + h2 2^128 with h2 small; r = r0 + r1 2^64. Four 64 x 64 -> 128 multiplies
// per block: the clamped r1 is a multiple of 4, so the terms at 2^128 and 2^192 fold back as
// multiples of s1 = 5 r1 / 4 (2^130 = 5 mod p).
struct Radix64 {
    static constexpr std::uint64_t kFullBlock = 1; // 2^128 in h2

    static void init(Limbs& r, Limbs& h, Pad& s, const std::byte* key) noexcept {
        // r with the bits RFC 8439 §2.5 clears ("clamping") already cleared.
        r = {read_le<std::uint64_t>(key) & 0x0ffffffc0fffffffU,
             read_le<std::uint64_t>(key + 8) & 0x0ffffffc0ffffffcU, 0, 0, 0};
        h = {};
        s = {read_le<std::uint64_t>(key + 16), read_le<std::uint64_t>(key + 24)};
    }

    static void blocks(const Limbs& r, Limbs& h, const std::byte* m, std::size_t count,
                       std::uint64_t high_bit) noexcept {
        using detail::hi;
        using detail::lo;
        using detail::mul;
        using detail::widen;
        const std::uint64_t r0 = r[0];
        const std::uint64_t r1 = r[1];
        const std::uint64_t s1 = r1 + (r1 >> 2U);
        std::uint64_t h0 = h[0];
        std::uint64_t h1 = h[1];
        std::uint64_t h2 = h[2];
        for (std::size_t i = 0; i < count; ++i, m += Poly1305::kBlockSize) {
            // h += the block, with its 2^128 bit
            detail::U128 t = widen(h0) + read_le<std::uint64_t>(m);
            h0 = lo(t);
            t = widen(h1) + read_le<std::uint64_t>(m + 8) + hi(t);
            h1 = lo(t);
            h2 += hi(t) + high_bit;

            // h *= r, partly reduced: h2 grows to about 2^62
            const detail::U128 d0 = mul(h0, r0) + mul(h1, s1);
            const detail::U128 d1 = mul(h0, r1) + mul(h1, r0) + widen(h2 * s1) + hi(d0);
            h0 = lo(d0);
            h1 = lo(d1);
            h2 = (h2 * r0) + hi(d1);

            // Fold what lies at 2^130 and above back in times 5: h2 ends at most 4.
            const std::uint64_t carry = (h2 & ~std::uint64_t{3}) + (h2 >> 2U);
            h2 &= 3;
            t = widen(h0) + carry;
            h0 = lo(t);
            t = widen(h1) + hi(t);
            h1 = lo(t);
            h2 += hi(t);
        }
        h = {h0, h1, h2, 0, 0};
    }

    static Poly1305::Tag finish(Limbs& h, const Pad& s) noexcept {
        using detail::hi;
        using detail::lo;
        using detail::widen;
        // h < 5 * 2^128 < 2p after a block. g = h - p = h + 5 - 2^130; h mod p is g when that
        // does not go negative, i.e. when g reaches bit 130.
        detail::U128 t = widen(h[0]) + 5;
        const std::uint64_t g0 = lo(t);
        t = widen(h[1]) + hi(t);
        const std::uint64_t g1 = lo(t);
        const std::uint64_t g2 = h[2] + hi(t);
        const std::uint64_t use_g = 0 - (g2 >> 2U);
        const std::uint64_t h0 = (h[0] & ~use_g) | (g0 & use_g);
        const std::uint64_t h1 = (h[1] & ~use_g) | (g1 & use_g);

        // tag = (h + s) mod 2^128
        t = widen(h0) + s[0];
        Poly1305::Tag tag; // NOLINT(cppcoreguidelines-pro-type-member-init)
        write_le(tag.data(), lo(t));
        t = widen(h1) + s[1] + hi(t);
        write_le(tag.data() + 8, lo(t));
        return tag;
    }
};

// --- Five 26-bit limbs (32-bit CPUs and arm64) -----------------------------------------------

struct Radix26 {
    static constexpr std::uint32_t kMask26 = (1U << 26U) - 1;
    static constexpr std::uint64_t kFullBlock = 1U << 24U; // 2^128 in limb 4

    static void init(Limbs& r, Limbs& h, Pad& s, const std::byte* key) noexcept {
        r = {read_le<std::uint32_t>(key) & 0x3ffffffU,
             (read_le<std::uint32_t>(key + 3) >> 2U) & 0x3ffff03U,
             (read_le<std::uint32_t>(key + 6) >> 4U) & 0x3ffc0ffU,
             (read_le<std::uint32_t>(key + 9) >> 6U) & 0x3f03fffU,
             (read_le<std::uint32_t>(key + 12) >> 8U) & 0x00fffffU};
        h = {};
        s = {read_le<std::uint64_t>(key + 16), read_le<std::uint64_t>(key + 24)};
    }

    static void blocks(const Limbs& r, Limbs& h, const std::byte* m, std::size_t count,
                       std::uint64_t high_bit) noexcept {
        using degitx::detail::multiply_32x32;
        const auto r0 = static_cast<std::uint32_t>(r[0]);
        const auto r1 = static_cast<std::uint32_t>(r[1]);
        const auto r2 = static_cast<std::uint32_t>(r[2]);
        const auto r3 = static_cast<std::uint32_t>(r[3]);
        const auto r4 = static_cast<std::uint32_t>(r[4]);
        const std::uint32_t s1 = r1 * 5;
        const std::uint32_t s2 = r2 * 5;
        const std::uint32_t s3 = r3 * 5;
        const std::uint32_t s4 = r4 * 5;
        auto h0 = static_cast<std::uint32_t>(h[0]);
        auto h1 = static_cast<std::uint32_t>(h[1]);
        auto h2 = static_cast<std::uint32_t>(h[2]);
        auto h3 = static_cast<std::uint32_t>(h[3]);
        auto h4 = static_cast<std::uint32_t>(h[4]);
        const auto high = static_cast<std::uint32_t>(high_bit);
        for (std::size_t i = 0; i < count; ++i, m += Poly1305::kBlockSize) {
            h0 += read_le<std::uint32_t>(m) & kMask26;
            h1 += (read_le<std::uint32_t>(m + 3) >> 2U) & kMask26;
            h2 += (read_le<std::uint32_t>(m + 6) >> 4U) & kMask26;
            h3 += (read_le<std::uint32_t>(m + 9) >> 6U) & kMask26;
            h4 += (read_le<std::uint32_t>(m + 12) >> 8U) | high;

            const std::uint64_t d0 = multiply_32x32(h0, r0) + multiply_32x32(h1, s4) +
                                     multiply_32x32(h2, s3) + multiply_32x32(h3, s2) +
                                     multiply_32x32(h4, s1);
            std::uint64_t d1 = multiply_32x32(h0, r1) + multiply_32x32(h1, r0) +
                               multiply_32x32(h2, s4) + multiply_32x32(h3, s3) +
                               multiply_32x32(h4, s2);
            std::uint64_t d2 = multiply_32x32(h0, r2) + multiply_32x32(h1, r1) +
                               multiply_32x32(h2, r0) + multiply_32x32(h3, s4) +
                               multiply_32x32(h4, s3);
            std::uint64_t d3 = multiply_32x32(h0, r3) + multiply_32x32(h1, r2) +
                               multiply_32x32(h2, r1) + multiply_32x32(h3, r0) +
                               multiply_32x32(h4, s4);
            std::uint64_t d4 = multiply_32x32(h0, r4) + multiply_32x32(h1, r3) +
                               multiply_32x32(h2, r2) + multiply_32x32(h3, r1) +
                               multiply_32x32(h4, r0);

            auto carry = static_cast<std::uint32_t>(d0 >> 26U);
            h0 = static_cast<std::uint32_t>(d0) & kMask26;
            d1 += carry;
            carry = static_cast<std::uint32_t>(d1 >> 26U);
            h1 = static_cast<std::uint32_t>(d1) & kMask26;
            d2 += carry;
            carry = static_cast<std::uint32_t>(d2 >> 26U);
            h2 = static_cast<std::uint32_t>(d2) & kMask26;
            d3 += carry;
            carry = static_cast<std::uint32_t>(d3 >> 26U);
            h3 = static_cast<std::uint32_t>(d3) & kMask26;
            d4 += carry;
            carry = static_cast<std::uint32_t>(d4 >> 26U);
            h4 = static_cast<std::uint32_t>(d4) & kMask26;
            h0 += carry * 5;
            carry = h0 >> 26U;
            h0 &= kMask26;
            h1 += carry;
        }
        h = {h0, h1, h2, h3, h4};
    }

    static Poly1305::Tag finish(Limbs& h, const Pad& s) noexcept {
        auto h0 = static_cast<std::uint32_t>(h[0]);
        auto h1 = static_cast<std::uint32_t>(h[1]);
        auto h2 = static_cast<std::uint32_t>(h[2]);
        auto h3 = static_cast<std::uint32_t>(h[3]);
        auto h4 = static_cast<std::uint32_t>(h[4]);
        std::uint32_t carry = h1 >> 26U;
        h1 &= kMask26;
        h2 += carry;
        carry = h2 >> 26U;
        h2 &= kMask26;
        h3 += carry;
        carry = h3 >> 26U;
        h3 &= kMask26;
        h4 += carry;
        carry = h4 >> 26U;
        h4 &= kMask26;
        h0 += carry * 5;
        carry = h0 >> 26U;
        h0 &= kMask26;
        h1 += carry;

        std::uint32_t g0 = h0 + 5;
        carry = g0 >> 26U;
        g0 &= kMask26;
        std::uint32_t g1 = h1 + carry;
        carry = g1 >> 26U;
        g1 &= kMask26;
        std::uint32_t g2 = h2 + carry;
        carry = g2 >> 26U;
        g2 &= kMask26;
        std::uint32_t g3 = h3 + carry;
        carry = g3 >> 26U;
        g3 &= kMask26;
        const std::uint32_t g4 = h4 + carry - (1U << 26U);
        const std::uint32_t use_g = (g4 >> 31U) - 1; // all ones when g >= 0
        h0 = (h0 & ~use_g) | (g0 & use_g);
        h1 = (h1 & ~use_g) | (g1 & use_g);
        h2 = (h2 & ~use_g) | (g2 & use_g);
        h3 = (h3 & ~use_g) | (g3 & use_g);
        h4 = (h4 & ~use_g) | (g4 & use_g);

        // h as four 32-bit words, plus s, modulo 2^128.
        const std::uint32_t w0 = h0 | (h1 << 26U);
        const std::uint32_t w1 = (h1 >> 6U) | (h2 << 20U);
        const std::uint32_t w2 = (h2 >> 12U) | (h3 << 14U);
        const std::uint32_t w3 = (h3 >> 18U) | (h4 << 8U);
        std::uint64_t f = std::uint64_t{w0} + static_cast<std::uint32_t>(s[0]);
        Poly1305::Tag tag; // NOLINT(cppcoreguidelines-pro-type-member-init)
        write_le(tag.data(), static_cast<std::uint32_t>(f));
        f = std::uint64_t{w1} + static_cast<std::uint32_t>(s[0] >> 32U) + (f >> 32U);
        write_le(tag.data() + 4, static_cast<std::uint32_t>(f));
        f = std::uint64_t{w2} + static_cast<std::uint32_t>(s[1]) + (f >> 32U);
        write_le(tag.data() + 8, static_cast<std::uint32_t>(f));
        f = std::uint64_t{w3} + static_cast<std::uint32_t>(s[1] >> 32U) + (f >> 32U);
        write_le(tag.data() + 12, static_cast<std::uint32_t>(f));
        return tag;
    }
};

// Two 64-bit words on x64 only: on arm64 the 26-bit limbs measured faster (an Android
// phone's big core: 973 against 835 MiB/s), as for X25519.
#if DEGITX_ARCH_X64
using Engine = Radix64;
#else
using Engine = Radix26;
#endif

// A one-shot computation's key-dependent locals, wiped in one go.
struct Scratch {
    Limbs r;
    Limbs h;
    Pad s;
    std::array<std::byte, Poly1305::kBlockSize> block;
};

template <class E>
Poly1305::Tag one_shot(std::span<const std::byte, 32> key,
                       std::span<const std::byte> data) noexcept {
    Scratch x{};
    E::init(x.r, x.h, x.s, key.data());
    const std::size_t full = data.size() / Poly1305::kBlockSize;
    if (full != 0) {
        E::blocks(x.r, x.h, data.data(), full, E::kFullBlock);
    }
    if (const std::size_t tail = data.size() % Poly1305::kBlockSize; tail != 0) {
        std::memcpy(x.block.data(), data.data() + (full * Poly1305::kBlockSize), tail);
        x.block[tail] = std::byte{1};
        E::blocks(x.r, x.h, x.block.data(), 1, 0);
    }
    const Poly1305::Tag tag = E::finish(x.h, x.s);
    secure_zero_object(x);
    return tag;
}

// Full blocks of `data`, the last one padded with zeros (still a full block: RFC 8439 §2.8 pads
// the AEAD's MAC input to 16 bytes, it does not end it).
template <class E>
void absorb_padded(Scratch& x, std::span<const std::byte> data) noexcept {
    const std::size_t full = data.size() / Poly1305::kBlockSize;
    if (full != 0) {
        E::blocks(x.r, x.h, data.data(), full, E::kFullBlock);
    }
    if (const std::size_t tail = data.size() % Poly1305::kBlockSize; tail != 0) {
        x.block.fill(std::byte{0});
        std::memcpy(x.block.data(), data.data() + (full * Poly1305::kBlockSize), tail);
        E::blocks(x.r, x.h, x.block.data(), 1, E::kFullBlock);
    }
}

} // namespace

Poly1305::Poly1305(std::span<const std::byte, kKeySize> key) noexcept {
    Engine::init(state_.r, state_.h, state_.s, key.data());
}

Poly1305::~Poly1305() {
    if (!finished_) { // finish() wiped it already
        secure_zero_object(state_);
    }
}

void Poly1305::update(std::span<const std::byte> data) noexcept {
    DEGITX_ASSERT(!finished_);
    if (data.empty()) {
        return;
    }
    const std::byte* input = data.data();
    std::size_t size = data.size();
    if (buffered_ != 0) {
        const std::size_t take = (std::min)(size, kBlockSize - buffered_);
        std::memcpy(state_.buffer.data() + buffered_, input, take);
        buffered_ += take;
        input += take;
        size -= take;
        if (buffered_ < kBlockSize) {
            return;
        }
        Engine::blocks(state_.r, state_.h, state_.buffer.data(), 1, Engine::kFullBlock);
        buffered_ = 0;
    }
    if (const std::size_t full = size / kBlockSize; full != 0) {
        Engine::blocks(state_.r, state_.h, input, full, Engine::kFullBlock);
        input += full * kBlockSize;
        size -= full * kBlockSize;
    }
    if (size != 0) {
        std::memcpy(state_.buffer.data(), input, size);
        buffered_ = size;
    }
}

Poly1305::Tag Poly1305::finish() noexcept {
    DEGITX_ASSERT(!finished_);
    if (buffered_ != 0) {
        // The last partial block: a 1 byte after the message, then zeros (RFC 8439 §2.5.1).
        state_.buffer[buffered_] = std::byte{1};
        std::memset(state_.buffer.data() + buffered_ + 1, 0, kBlockSize - buffered_ - 1);
        Engine::blocks(state_.r, state_.h, state_.buffer.data(), 1, 0);
    }
    const Tag tag = Engine::finish(state_.h, state_.s);
    secure_zero_object(state_);
    buffered_ = 0;
    finished_ = true;
    return tag;
}

Poly1305::Tag Poly1305::compute(std::span<const std::byte, kKeySize> key,
                                std::span<const std::byte> data) noexcept {
    return one_shot<Engine>(key, data);
}

namespace detail {

Poly1305::Tag poly1305_aead_tag(std::span<const std::byte, 32> key, std::span<const std::byte> aad,
                                std::span<const std::byte> ciphertext) noexcept {
    Scratch x{};
    Engine::init(x.r, x.h, x.s, key.data());
    absorb_padded<Engine>(x, aad);
    absorb_padded<Engine>(x, ciphertext);
    write_le(x.block.data(), static_cast<std::uint64_t>(aad.size()));
    write_le(x.block.data() + 8, static_cast<std::uint64_t>(ciphertext.size()));
    Engine::blocks(x.r, x.h, x.block.data(), 1, Engine::kFullBlock);
    const Poly1305::Tag tag = Engine::finish(x.h, x.s);
    secure_zero_object(x);
    return tag;
}

Poly1305::Tag poly1305_radix64(std::span<const std::byte, 32> key,
                               std::span<const std::byte> data) noexcept {
    return one_shot<Radix64>(key, data);
}

Poly1305::Tag poly1305_radix26(std::span<const std::byte, 32> key,
                               std::span<const std::byte> data) noexcept {
    return one_shot<Radix26>(key, data);
}

} // namespace detail
} // namespace degitx::crypto
