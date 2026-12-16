// SHA-1, written from FIPS 180-4 §6.1, with kernels for the x86 SHA extensions and the ARMv8
// SHA-1 instructions, chosen once at run time.

#include <degitx/core/assert.hpp>
#include <degitx/core/compiler.hpp>
#include <degitx/core/endian.hpp>
#include <degitx/core/platform/cpu_features.hpp>
#include <degitx/crypto/detail/block_hash.hpp>
#include <degitx/crypto/platform/sha_isa.hpp>
#include <degitx/crypto/sha1.hpp>

#include <bit>
#include <utility>

namespace degitx::crypto {
namespace {

using State = std::array<std::uint32_t, 5>;

// All kernels compress `count` whole blocks at `blocks` into `state`.
using Kernel = void (*)(State& state, const std::byte* blocks, std::size_t count) noexcept;

// --- Portable --------------------------------------------------------------------------------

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

void compress_portable(State& state, const std::byte* blocks, std::size_t count) noexcept {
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

// --- x86 SHA extensions ----------------------------------------------------------------------
//
// The instructions keep a b c d in one vector (a in the top lane) and carry e in the top lane of
// a second one, which sha1nexte rotates and adds to the next group's words. Each group of four
// rounds uses one schedule vector and helps extend the vectors for the groups ahead
// (sha1msg1, an XOR, sha1msg2), as Intel's description of the instructions lays out.
// Vectors are kept in plain arrays, as in sha256.cpp (std::array drops their attributes).

#if DEGITX_HAS_X86_SHA
// The kernels exist to use the SHA instructions, which have no portable spelling.
// NOLINTBEGIN(portability-simd-intrinsics)

template <std::size_t Group>
DEGITX_TARGET_X86_SHA DEGITX_FORCEINLINE void x86_group(__m128i& abcd, __m128i (&e)[2],
                                                        __m128i (&w)[4]) noexcept {
    const __m128i current = w[Group % 4];
    if constexpr (Group == 0) {
        e[0] = _mm_add_epi32(e[0], current);
    } else {
        e[Group % 2] = _mm_sha1nexte_epu32(e[Group % 2], current);
    }
    e[(Group + 1) % 2] = abcd;
    if constexpr (Group >= 3 && Group <= 18) {
        __m128i& next = w[(Group + 1) % 4];
        next = _mm_sha1msg2_epu32(next, current);
    }
    abcd = _mm_sha1rnds4_epu32(abcd, e[Group % 2], static_cast<int>(Group / 5));
    if constexpr (Group >= 1 && Group <= 16) {
        __m128i& previous = w[(Group + 3) % 4];
        previous = _mm_sha1msg1_epu32(previous, current);
    }
    if constexpr (Group >= 2 && Group <= 17) {
        __m128i& two_back = w[(Group + 2) % 4];
        two_back = _mm_xor_si128(two_back, current);
    }
}

template <std::size_t... Group>
DEGITX_TARGET_X86_SHA DEGITX_FORCEINLINE void
x86_rounds(__m128i& abcd, __m128i (&e)[2], __m128i (&w)[4],
           std::index_sequence<Group...> /*groups*/) noexcept {
    (x86_group<Group>(abcd, e, w), ...);
}

DEGITX_TARGET_X86_SHA void compress_x86(State& state, const std::byte* blocks,
                                        std::size_t count) noexcept {
    // The words go in with the first in the top lane: reverse all 16 bytes.
    const __m128i byte_swap = _mm_setr_epi8(15, 14, 13, 12, 11, 10, 9, 8, 7, 6, 5, 4, 3, 2, 1, 0);
    __m128i abcd =
        _mm_shuffle_epi32(_mm_loadu_si128(reinterpret_cast<const __m128i*>(state.data())), 0x1B);
    __m128i e[2]{_mm_set_epi32(static_cast<int>(state[4]), 0, 0, 0), _mm_setzero_si128()};
    for (; count != 0; --count, blocks += Sha1::kBlockSize) {
        const __m128i abcd_start = abcd;
        const __m128i e_start = e[0];
        __m128i w[4]; // NOLINT(cppcoreguidelines-pro-type-member-init)
        for (std::size_t i = 0; i < 4; ++i) {
            w[i] = _mm_shuffle_epi8(
                _mm_loadu_si128(reinterpret_cast<const __m128i*>(blocks + (16 * i))), byte_swap);
        }
        x86_rounds(abcd, e, w, std::make_index_sequence<20>{});
        e[0] = _mm_sha1nexte_epu32(e[0], e_start);
        abcd = _mm_add_epi32(abcd, abcd_start);
    }
    _mm_storeu_si128(reinterpret_cast<__m128i*>(state.data()), _mm_shuffle_epi32(abcd, 0x1B));
    state[4] = static_cast<std::uint32_t>(_mm_extract_epi32(e[0], 3));
}

// NOLINTEND(portability-simd-intrinsics)
#endif // DEGITX_HAS_X86_SHA

// --- ARMv8 SHA-1 instructions ----------------------------------------------------------------
//
// a b c d is one vector in natural order, e a scalar. Each group of four rounds uses one
// schedule vector, then extends it for the group four ahead (sha1su0 / sha1su1).

#if DEGITX_HAS_ARM_SHA
// NOLINTBEGIN(portability-simd-intrinsics): as above

template <std::size_t Group>
DEGITX_TARGET_ARM_SHA DEGITX_FORCEINLINE void arm_group(uint32x4_t& abcd, std::uint32_t& e,
                                                        uint32x4_t (&w)[4]) noexcept {
    const uint32x4_t current = w[Group % 4];
    const uint32x4_t input = vaddq_u32(current, vdupq_n_u32(kPhaseConstants[Group / 5]));
    if constexpr (Group < 16) {
        w[Group % 4] = vsha1su1q_u32(vsha1su0q_u32(current, w[(Group + 1) % 4], w[(Group + 2) % 4]),
                                     w[(Group + 3) % 4]);
    }
    const std::uint32_t next_e = vsha1h_u32(vgetq_lane_u32(abcd, 0));
    if constexpr (Group < 5) {
        abcd = vsha1cq_u32(abcd, e, input); // choose
    } else if constexpr (Group >= 10 && Group < 15) {
        abcd = vsha1mq_u32(abcd, e, input); // majority
    } else {
        abcd = vsha1pq_u32(abcd, e, input); // parity
    }
    e = next_e;
}

template <std::size_t... Group>
DEGITX_TARGET_ARM_SHA DEGITX_FORCEINLINE void
arm_rounds(uint32x4_t& abcd, std::uint32_t& e, uint32x4_t (&w)[4],
           std::index_sequence<Group...> /*groups*/) noexcept {
    (arm_group<Group>(abcd, e, w), ...);
}

DEGITX_TARGET_ARM_SHA void compress_arm(State& state, const std::byte* blocks,
                                        std::size_t count) noexcept {
    uint32x4_t abcd = vld1q_u32(state.data());
    std::uint32_t e = state[4];
    for (; count != 0; --count, blocks += Sha1::kBlockSize) {
        const uint32x4_t abcd_start = abcd;
        const std::uint32_t e_start = e;
        uint32x4_t w[4]; // NOLINT(cppcoreguidelines-pro-type-member-init)
        for (std::size_t i = 0; i < 4; ++i) {
            // Big-endian words: reverse the bytes of each 32-bit lane.
            w[i] = vreinterpretq_u32_u8(
                vrev32q_u8(vld1q_u8(reinterpret_cast<const std::uint8_t*>(blocks + (16 * i)))));
        }
        arm_rounds(abcd, e, w, std::make_index_sequence<20>{});
        abcd = vaddq_u32(abcd, abcd_start);
        e += e_start;
    }
    vst1q_u32(state.data(), abcd);
    state[4] = e;
}

// NOLINTEND(portability-simd-intrinsics)
#endif // DEGITX_HAS_ARM_SHA

// --- Selection -------------------------------------------------------------------------------

Kernel select_kernel() noexcept {
#if DEGITX_HAS_X86_SHA
    const degitx::detail::CpuFeatures& cpu = degitx::detail::cpu_features();
    if (cpu.sha && cpu.ssse3 && cpu.sse41) {
        return &compress_x86;
    }
#elif DEGITX_HAS_ARM_SHA
    if (degitx::detail::cpu_features().arm_sha1) {
        return &compress_arm;
    }
#endif
    return &compress_portable;
}

// A function-local static rather than a global: other static initializers may hash before this
// translation unit's globals would be initialized.
Kernel kernel() noexcept {
    static const Kernel kKernel = select_kernel();
    return kKernel;
}

} // namespace

void Sha1::update(std::span<const std::byte> data) noexcept {
    detail::absorb(
        buffer_, buffered_, length_, data,
        [this](const std::byte* blocks, std::size_t count) { kernel()(state_, blocks, count); });
}

Sha1::Digest Sha1::finish() noexcept {
    detail::pad_and_finish<kBlockSize, 8>(
        buffer_, buffered_, length_,
        [this](const std::byte* blocks, std::size_t count) { kernel()(state_, blocks, count); });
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

namespace detail {

void sha1_compress(std::array<std::uint32_t, 5>& state,
                   std::span<const std::byte> blocks) noexcept {
    DEGITX_ASSERT(blocks.size() % Sha1::kBlockSize == 0);
    kernel()(state, blocks.data(), blocks.size() / Sha1::kBlockSize);
}

void sha1_compress_portable(std::array<std::uint32_t, 5>& state,
                            std::span<const std::byte> blocks) noexcept {
    DEGITX_ASSERT(blocks.size() % Sha1::kBlockSize == 0);
    compress_portable(state, blocks.data(), blocks.size() / Sha1::kBlockSize);
}

bool sha1_is_hardware() noexcept {
    return kernel() != &compress_portable;
}

} // namespace detail
} // namespace degitx::crypto
