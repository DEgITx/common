// X25519, written from RFC 7748 §5: the Montgomery ladder over GF(2^255 - 19), with the
// field in five 51-bit limbs (64 x 64 -> 128 multiplies) on x64 and in ten limbs of
// alternately 26 and 25 bits (32 x 32 -> 64 multiplies) elsewhere. Products that reach
// 2^255 fold back in times 19 (2^255 = 19 mod p).
//
// Constant time: the ladder runs all 255 steps, swaps with masks rather than branches, reads
// the scalar's bits at positions that do not depend on it, and the field code has no branches
// or table lookups at all.

#include <degitx/core/compiler.hpp>
#include <degitx/core/detail/int128.hpp>
#include <degitx/core/endian.hpp>
#include <degitx/core/platform.hpp>
#include <degitx/crypto/memory.hpp>
#include <degitx/crypto/platform/uint128.hpp>
#include <degitx/crypto/x25519.hpp>

#include <cstring>
#include <utility>

namespace degitx::crypto {
namespace {

// --- Five 51-bit limbs (x64) -----------------------------------------------------------------

struct Fe51 {
    using Limbs = std::array<std::uint64_t, 5>;
    static constexpr std::uint64_t kMask = (std::uint64_t{1} << 51U) - 1;

    static Limbs zero() noexcept { return {0, 0, 0, 0, 0}; }
    static Limbs one() noexcept { return {1, 0, 0, 0, 0}; }

    // The low 255 bits of a little-endian number; bit 255 is ignored (RFC 7748 §5).
    static Limbs load(const std::byte* b) noexcept {
        return {read_le<std::uint64_t>(b) & kMask, (read_le<std::uint64_t>(b + 6) >> 3U) & kMask,
                (read_le<std::uint64_t>(b + 12) >> 6U) & kMask,
                (read_le<std::uint64_t>(b + 19) >> 1U) & kMask,
                (read_le<std::uint64_t>(b + 24) >> 12U) & kMask};
    }

    // The canonical encoding: the value reduced below p.
    static void store(std::byte* out, Limbs h) noexcept {
        for (int pass = 0; pass < 2; ++pass) {
            h[1] += h[0] >> 51U;
            h[0] &= kMask;
            h[2] += h[1] >> 51U;
            h[1] &= kMask;
            h[3] += h[2] >> 51U;
            h[2] &= kMask;
            h[4] += h[3] >> 51U;
            h[3] &= kMask;
            h[0] += 19 * (h[4] >> 51U);
            h[4] &= kMask;
        }
        // Now h < 2^255 + 19 * small; h >= p exactly when h + 19 carries out of bit 255.
        std::uint64_t q = (h[0] + 19) >> 51U;
        q = (h[1] + q) >> 51U;
        q = (h[2] + q) >> 51U;
        q = (h[3] + q) >> 51U;
        q = (h[4] + q) >> 51U;
        h[0] += 19 * q;
        h[1] += h[0] >> 51U;
        h[0] &= kMask;
        h[2] += h[1] >> 51U;
        h[1] &= kMask;
        h[3] += h[2] >> 51U;
        h[2] &= kMask;
        h[4] += h[3] >> 51U;
        h[3] &= kMask;
        h[4] &= kMask; // drops 2^255, i.e. subtracts p together with the 19 added above
        write_le(out, h[0] | (h[1] << 51U));
        write_le(out + 8, (h[1] >> 13U) | (h[2] << 38U));
        write_le(out + 16, (h[2] >> 26U) | (h[3] << 25U));
        write_le(out + 24, (h[3] >> 39U) | (h[4] << 12U));
    }

    static Limbs add(const Limbs& a, const Limbs& b) noexcept {
        return {a[0] + b[0], a[1] + b[1], a[2] + b[2], a[3] + b[3], a[4] + b[4]};
    }

    // a - b + 2p, so that no limb goes negative; b must be reduced (a product's output).
    static Limbs sub(const Limbs& a, const Limbs& b) noexcept {
        constexpr std::uint64_t kTwoP0 = (kMask - 18) * 2;
        constexpr std::uint64_t kTwoP = kMask * 2;
        return {a[0] + kTwoP0 - b[0], a[1] + kTwoP - b[1], a[2] + kTwoP - b[2], a[3] + kTwoP - b[3],
                a[4] + kTwoP - b[4]};
    }

    static Limbs carry(detail::U128 r0, detail::U128 r1, detail::U128 r2, detail::U128 r3,
                       detail::U128 r4) noexcept {
        Limbs h; // NOLINT(cppcoreguidelines-pro-type-member-init): every limb written below
        r1 = r1 + detail::shr(r0, 51);
        h[0] = detail::lo(r0) & kMask;
        r2 = r2 + detail::shr(r1, 51);
        h[1] = detail::lo(r1) & kMask;
        r3 = r3 + detail::shr(r2, 51);
        h[2] = detail::lo(r2) & kMask;
        r4 = r4 + detail::shr(r3, 51);
        h[3] = detail::lo(r3) & kMask;
        h[4] = detail::lo(r4) & kMask;
        h[0] += 19 * detail::shr(r4, 51);
        h[1] += h[0] >> 51U;
        h[0] &= kMask;
        return h;
    }

    static Limbs mul(const Limbs& a, const Limbs& b) noexcept {
        using detail::mul;
        const std::uint64_t b1 = b[1] * 19;
        const std::uint64_t b2 = b[2] * 19;
        const std::uint64_t b3 = b[3] * 19;
        const std::uint64_t b4 = b[4] * 19;
        return carry(
            mul(a[0], b[0]) + mul(a[1], b4) + mul(a[2], b3) + mul(a[3], b2) + mul(a[4], b1),
            mul(a[0], b[1]) + mul(a[1], b[0]) + mul(a[2], b4) + mul(a[3], b3) + mul(a[4], b2),
            mul(a[0], b[2]) + mul(a[1], b[1]) + mul(a[2], b[0]) + mul(a[3], b4) + mul(a[4], b3),
            mul(a[0], b[3]) + mul(a[1], b[2]) + mul(a[2], b[1]) + mul(a[3], b[0]) + mul(a[4], b4),
            mul(a[0], b[4]) + mul(a[1], b[3]) + mul(a[2], b[2]) + mul(a[3], b[1]) +
                mul(a[4], b[0]));
    }

    static Limbs sq(const Limbs& a) noexcept {
        using detail::mul;
        const std::uint64_t d0 = a[0] * 2;
        const std::uint64_t d1 = a[1] * 2;
        const std::uint64_t d2 = a[2] * 2;
        const std::uint64_t a3_19 = a[3] * 19;
        const std::uint64_t a4_19 = a[4] * 19;
        return carry(mul(a[0], a[0]) + mul(d1, a4_19) + mul(d2, a3_19),
                     mul(d0, a[1]) + mul(d2, a4_19) + mul(a[3], a3_19),
                     mul(d0, a[2]) + mul(a[1], a[1]) + mul(a[3] * 2, a4_19),
                     mul(d0, a[3]) + mul(d1, a[2]) + mul(a[4], a4_19),
                     mul(d0, a[4]) + mul(d1, a[3]) + mul(a[2], a[2]));
    }

    static Limbs mul121665(const Limbs& a) noexcept {
        using detail::mul;
        return carry(mul(a[0], 121665), mul(a[1], 121665), mul(a[2], 121665), mul(a[3], 121665),
                     mul(a[4], 121665));
    }

    // Swaps a and b when swap is 1, leaves them when it is 0, in the same time either way.
    static void cswap(Limbs& a, Limbs& b, std::uint64_t swap) noexcept {
        const std::uint64_t mask = 0 - swap;
        for (std::size_t i = 0; i < a.size(); ++i) {
            const std::uint64_t x = mask & (a[i] ^ b[i]);
            a[i] ^= x;
            b[i] ^= x;
        }
    }
};

// --- Ten limbs of 26 and 25 bits (32-bit CPUs and arm64) -------------------------------------

struct Fe25 {
    using Limbs = std::array<std::uint32_t, 10>;
    static constexpr std::uint32_t kMask26 = (1U << 26U) - 1;
    static constexpr std::uint32_t kMask25 = (1U << 25U) - 1;
    // Limb i holds bits from kShift[i]: even limbs are 26 bits wide, odd ones 25.
    static constexpr std::array<unsigned, 10> kShift{0, 26, 51, 77, 102, 128, 153, 179, 204, 230};

    static constexpr std::uint32_t mask(std::size_t i) noexcept {
        return i % 2 == 0 ? kMask26 : kMask25;
    }
    static constexpr unsigned width(std::size_t i) noexcept { return i % 2 == 0 ? 26 : 25; }

    static Limbs zero() noexcept { return {}; }
    static Limbs one() noexcept { return {1, 0, 0, 0, 0, 0, 0, 0, 0, 0}; }

    static Limbs load(const std::byte* b) noexcept {
        std::array<std::byte, 32> bytes; // NOLINT(cppcoreguidelines-pro-type-member-init)
        std::memcpy(bytes.data(), b, bytes.size());
        bytes[31] &= std::byte{0x7f}; // bit 255 is ignored (RFC 7748 §5)
        Limbs h; // NOLINT(cppcoreguidelines-pro-type-member-init): every limb written below
        for (std::size_t i = 0; i < h.size(); ++i) {
            const std::size_t first = kShift[i] / 8;
            std::uint64_t window = 0;
            for (std::size_t j = 0; j < 5 && first + j < bytes.size(); ++j) {
                window |= std::uint64_t{std::to_integer<std::uint8_t>(bytes[first + j])} << (8 * j);
            }
            h[i] = static_cast<std::uint32_t>(window >> (kShift[i] % 8)) & mask(i);
        }
        return h;
    }

    // One pass of carries; limbs end in range (limb 1 may keep a small excess).
    static void reduce(Limbs& h) noexcept {
        for (std::size_t i = 0; i < 9; ++i) {
            h[i + 1] += h[i] >> width(i);
            h[i] &= mask(i);
        }
        h[0] += 19 * (h[9] >> 25U);
        h[9] &= kMask25;
        h[1] += h[0] >> 26U;
        h[0] &= kMask26;
    }

    static void store(std::byte* out, Limbs h) noexcept {
        reduce(h);
        reduce(h);
        std::uint32_t q = (h[0] + 19) >> 26U; // as for Fe51: h >= p when h + 19 reaches 2^255
        for (std::size_t i = 1; i < h.size(); ++i) {
            q = (h[i] + q) >> width(i);
        }
        h[0] += 19 * q;
        for (std::size_t i = 0; i < 9; ++i) {
            h[i + 1] += h[i] >> width(i);
            h[i] &= mask(i);
        }
        h[9] &= kMask25;
        std::array<std::uint64_t, 4> words{};
        for (std::size_t i = 0; i < h.size(); ++i) {
            const std::size_t word = kShift[i] / 64;
            const unsigned shift = kShift[i] % 64;
            words[word] |= std::uint64_t{h[i]} << shift;
            if (shift + width(i) > 64) {
                words[word + 1] |= std::uint64_t{h[i]} >> (64 - shift);
            }
        }
        for (std::size_t i = 0; i < words.size(); ++i) {
            write_le(out + (8 * i), words[i]);
        }
    }

    static Limbs add(const Limbs& a, const Limbs& b) noexcept {
        Limbs r; // NOLINT(cppcoreguidelines-pro-type-member-init)
        for (std::size_t i = 0; i < r.size(); ++i) {
            r[i] = a[i] + b[i];
        }
        return r;
    }

    // a - b + 2p; b must be reduced.
    static Limbs sub(const Limbs& a, const Limbs& b) noexcept {
        Limbs r; // NOLINT(cppcoreguidelines-pro-type-member-init)
        r[0] = a[0] + ((kMask26 - 18) * 2) - b[0];
        for (std::size_t i = 1; i < r.size(); ++i) {
            r[i] = a[i] + (mask(i) * 2) - b[i];
        }
        return r;
    }

    // Carries the ten column sums into limbs.
    static Limbs carry(std::array<std::uint64_t, 10>& r) noexcept {
        Limbs h; // NOLINT(cppcoreguidelines-pro-type-member-init): every limb written below
        for (std::size_t i = 0; i < 9; ++i) {
            r[i + 1] += r[i] >> width(i);
            h[i] = static_cast<std::uint32_t>(r[i]) & mask(i);
        }
        h[9] = static_cast<std::uint32_t>(r[9]) & kMask25;
        const std::uint64_t h0 = std::uint64_t{h[0]} + (19 * (r[9] >> 25U));
        h[0] = static_cast<std::uint32_t>(h0) & kMask26;
        h[1] += static_cast<std::uint32_t>(h0 >> 26U);
        return h;
    }

    // Column K of a product: the terms a[I] * b[J] with I + J = K or K + 10. A term of two odd
    // limbs counts twice (25 + 25 bits of position fall one bit short of the limb boundary), a
    // term past 2^255 times 19: the callers pass a2 = 2a and b19 = 19b to pick from.
    template <std::size_t K, std::size_t I>
    DEGITX_FORCEINLINE static std::uint64_t term(const Limbs& a, const Limbs& a2, const Limbs& b,
                                                 const Limbs& b19) noexcept {
        constexpr std::size_t kJ = (K + 10 - I) % 10;
        constexpr bool kWraps = I + kJ >= 10;
        constexpr bool kBothOdd = I % 2 == 1 && kJ % 2 == 1;
        return degitx::detail::multiply_32x32(kBothOdd ? a2[I] : a[I], kWraps ? b19[kJ] : b[kJ]);
    }

    template <std::size_t K, std::size_t... I>
    DEGITX_FORCEINLINE static std::uint64_t column(const Limbs& a, const Limbs& a2, const Limbs& b,
                                                   const Limbs& b19,
                                                   std::index_sequence<I...> /*terms*/) noexcept {
        return (term<K, I>(a, a2, b, b19) + ...);
    }

    template <std::size_t... K>
    DEGITX_FORCEINLINE static Limbs multiply(const Limbs& a, const Limbs& b,
                                             std::index_sequence<K...> /*columns*/) noexcept {
        Limbs a2;  // NOLINT(cppcoreguidelines-pro-type-member-init)
        Limbs b19; // NOLINT(cppcoreguidelines-pro-type-member-init)
        for (std::size_t i = 0; i < a.size(); ++i) {
            a2[i] = a[i] * 2;
            b19[i] = b[i] * 19;
        }
        std::array<std::uint64_t, 10> r{
            column<K>(a, a2, b, b19, std::make_index_sequence<10>{})...};
        return carry(r);
    }

    static Limbs mul(const Limbs& a, const Limbs& b) noexcept {
        return multiply(a, b, std::make_index_sequence<10>{});
    }

    // Column K of a square: each pair I < J once, doubled, and each I == J once.
    template <std::size_t K, std::size_t I>
    DEGITX_FORCEINLINE static std::uint64_t
    square_term(const Limbs& a, const Limbs& a2, const Limbs& a4, const Limbs& a19) noexcept {
        constexpr std::size_t kJ = (K + 10 - I) % 10;
        if constexpr (I > kJ) {
            return 0;
        } else {
            constexpr bool kWraps = I + kJ >= 10;
            constexpr bool kBothOdd = I % 2 == 1 && kJ % 2 == 1;
            constexpr unsigned kFactor = (I < kJ ? 2U : 1U) * (kBothOdd ? 2U : 1U);
            const std::uint32_t y = kWraps ? a19[kJ] : a[kJ];
            if constexpr (kFactor == 4) {
                return degitx::detail::multiply_32x32(a4[I], y);
            } else if constexpr (kFactor == 2) {
                return degitx::detail::multiply_32x32(a2[I], y);
            } else {
                return degitx::detail::multiply_32x32(a[I], y);
            }
        }
    }

    template <std::size_t K, std::size_t... I>
    DEGITX_FORCEINLINE static std::uint64_t
    square_column(const Limbs& a, const Limbs& a2, const Limbs& a4, const Limbs& a19,
                  std::index_sequence<I...> /*terms*/) noexcept {
        return (square_term<K, I>(a, a2, a4, a19) + ...);
    }

    template <std::size_t... K>
    DEGITX_FORCEINLINE static Limbs square(const Limbs& a,
                                           std::index_sequence<K...> /*columns*/) noexcept {
        Limbs a2;  // NOLINT(cppcoreguidelines-pro-type-member-init)
        Limbs a4;  // NOLINT(cppcoreguidelines-pro-type-member-init)
        Limbs a19; // NOLINT(cppcoreguidelines-pro-type-member-init)
        for (std::size_t i = 0; i < a.size(); ++i) {
            a2[i] = a[i] * 2;
            a4[i] = a[i] * 4;
            a19[i] = a[i] * 19;
        }
        std::array<std::uint64_t, 10> r{
            square_column<K>(a, a2, a4, a19, std::make_index_sequence<10>{})...};
        return carry(r);
    }

    static Limbs sq(const Limbs& a) noexcept { return square(a, std::make_index_sequence<10>{}); }

    static Limbs mul121665(const Limbs& a) noexcept {
        std::array<std::uint64_t, 10> r; // NOLINT(cppcoreguidelines-pro-type-member-init)
        for (std::size_t i = 0; i < r.size(); ++i) {
            r[i] = degitx::detail::multiply_32x32(a[i], 121665);
        }
        return carry(r);
    }

    static void cswap(Limbs& a, Limbs& b, std::uint32_t swap) noexcept {
        const std::uint32_t mask = 0 - swap;
        for (std::size_t i = 0; i < a.size(); ++i) {
            const std::uint32_t x = mask & (a[i] ^ b[i]);
            a[i] ^= x;
            b[i] ^= x;
        }
    }
};

// --- The ladder ------------------------------------------------------------------------------

template <class F>
typename F::Limbs square_times(typename F::Limbs a, int times) noexcept {
    for (int i = 0; i < times; ++i) {
        a = F::sq(a);
    }
    return a;
}

// z^(p - 2) = z^(2^255 - 21) = 1/z, by the usual chain of 254 squarings and 11 multiplications.
template <class F>
typename F::Limbs invert(const typename F::Limbs& z) noexcept {
    const auto z2 = F::sq(z);                                      // 2
    const auto z9 = F::mul(square_times<F>(z2, 2), z);             // 9
    const auto z11 = F::mul(z9, z2);                               // 11
    const auto z_5 = F::mul(F::sq(z11), z9);                       // 2^5 - 1
    const auto z_10 = F::mul(square_times<F>(z_5, 5), z_5);        // 2^10 - 1
    const auto z_20 = F::mul(square_times<F>(z_10, 10), z_10);     // 2^20 - 1
    const auto z_40 = F::mul(square_times<F>(z_20, 20), z_20);     // 2^40 - 1
    const auto z_50 = F::mul(square_times<F>(z_40, 10), z_10);     // 2^50 - 1
    const auto z_100 = F::mul(square_times<F>(z_50, 50), z_50);    // 2^100 - 1
    const auto z_200 = F::mul(square_times<F>(z_100, 100), z_100); // 2^200 - 1
    const auto z_250 = F::mul(square_times<F>(z_200, 50), z_50);   // 2^250 - 1
    return F::mul(square_times<F>(z_250, 5), z11);                 // 2^255 - 21
}

template <class F>
X25519::Key ladder(const std::byte* scalar, const std::byte* u) noexcept {
    using Limbs = typename F::Limbs;
    using Word = typename Limbs::value_type;
    std::array<std::byte, 32> k; // NOLINT(cppcoreguidelines-pro-type-member-init)
    std::memcpy(k.data(), scalar, k.size());
    // Clamping (RFC 7748 §5): a multiple of the cofactor 8, with bit 254 set.
    k[0] &= std::byte{248};
    k[31] &= std::byte{127};
    k[31] |= std::byte{64};

    const Limbs x1 = F::load(u);
    Limbs x2 = F::one();
    Limbs z2 = F::zero();
    Limbs x3 = x1;
    Limbs z3 = F::one();
    Word swap = 0;
    for (int t = 254; t >= 0; --t) {
        const auto index = static_cast<std::size_t>(t);
        const Word bit = (std::to_integer<Word>(k[index / 8]) >> (index % 8)) & 1U;
        swap ^= bit;
        F::cswap(x2, x3, swap);
        F::cswap(z2, z3, swap);
        swap = bit;

        const Limbs a = F::add(x2, z2);
        const Limbs aa = F::sq(a);
        const Limbs b = F::sub(x2, z2);
        const Limbs bb = F::sq(b);
        const Limbs e = F::sub(aa, bb);
        const Limbs c = F::add(x3, z3);
        const Limbs d = F::sub(x3, z3);
        const Limbs da = F::mul(d, a);
        const Limbs cb = F::mul(c, b);
        x3 = F::sq(F::add(da, cb));
        z3 = F::mul(x1, F::sq(F::sub(da, cb)));
        x2 = F::mul(aa, bb);
        z2 = F::mul(e, F::add(aa, F::mul121665(e)));
    }
    F::cswap(x2, x3, swap);
    F::cswap(z2, z3, swap);

    X25519::Key out; // NOLINT(cppcoreguidelines-pro-type-member-init)
    F::store(out.data(), F::mul(x2, invert<F>(z2)));
    secure_zero(k);
    secure_zero_object(x2);
    secure_zero_object(z2);
    secure_zero_object(x3);
    secure_zero_object(z3);
    return out;
}

// The 51-bit limbs on x64 only: on arm64 the ten 32 x 32 -> 64 products per column, which
// fuse into multiply-adds, beat the 64 x 64 -> 128 ones that need a separate high-half
// multiply (an Android phone's big core: 129 µs against 179 µs per X25519).
#if DEGITX_ARCH_X64
using Field = Fe51;
#else
using Field = Fe25;
#endif

constexpr X25519::Key kBasePoint{std::byte{9}};

} // namespace

X25519::Key X25519::public_key(std::span<const std::byte, kKeySize> private_key) noexcept {
    return ladder<Field>(private_key.data(), kBasePoint.data());
}

Result<X25519::Key> X25519::shared_secret(std::span<const std::byte, kKeySize> private_key,
                                          std::span<const std::byte, kKeySize> peer_public_key) {
    Key shared = ladder<Field>(private_key.data(), peer_public_key.data());
    // All zeros? Every byte is looked at whatever came before, so the time reveals nothing
    // else about the value (RFC 7748 §6.1).
    unsigned bits = 0;
    for (const std::byte b : shared) {
        bits |= std::to_integer<unsigned>(b);
    }
    if (bits == 0) {
        return Error{Errc::invalid_argument, "X25519: the peer's public key has small order"};
    }
    return shared;
}

X25519::Key X25519::multiply(std::span<const std::byte, kKeySize> scalar,
                             std::span<const std::byte, kKeySize> u) noexcept {
    return ladder<Field>(scalar.data(), u.data());
}

namespace detail {

X25519::Key x25519_radix51(std::span<const std::byte, 32> scalar,
                           std::span<const std::byte, 32> u) noexcept {
    return ladder<Fe51>(scalar.data(), u.data());
}

X25519::Key x25519_radix25(std::span<const std::byte, 32> scalar,
                           std::span<const std::byte, 32> u) noexcept {
    return ladder<Fe25>(scalar.data(), u.data());
}

} // namespace detail
} // namespace degitx::crypto
