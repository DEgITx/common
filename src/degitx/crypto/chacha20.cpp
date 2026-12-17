// ChaCha20, written from RFC 8439 §2.1–2.4, with 4-way SSE2 and NEON kernels and an 8-way AVX2
// kernel that compute several blocks at once: each vector holds one state word of 4 (8)
// consecutive blocks, so the rounds are the scalar ones on vectors, and a transposition at the
// end turns the word vectors back into blocks.

#include <degitx/core/assert.hpp>
#include <degitx/core/compiler.hpp>
#include <degitx/core/endian.hpp>
#include <degitx/core/platform/cpu_features.hpp>
#include <degitx/crypto/chacha20.hpp>
#include <degitx/crypto/memory.hpp>
#include <degitx/crypto/platform/chacha20_core.hpp>
#include <degitx/crypto/platform/simd_isa.hpp>

#include <algorithm>
#include <bit>
#include <cstring>

namespace degitx::crypto {
namespace {

using detail::ChaChaState;

using Kernel = void (*)(const ChaChaState& state, const std::byte* input, std::byte* output,
                        std::size_t blocks) noexcept;

// --- Portable --------------------------------------------------------------------------------

DEGITX_FORCEINLINE void quarter_round(std::uint32_t& a, std::uint32_t& b, std::uint32_t& c,
                                      std::uint32_t& d) noexcept {
    a += b;
    d = std::rotl(d ^ a, 16);
    c += d;
    b = std::rotl(b ^ c, 12);
    a += b;
    d = std::rotl(d ^ a, 8);
    c += d;
    b = std::rotl(b ^ c, 7);
}

// The keystream block of `counter` as 16 words.
DEGITX_FORCEINLINE void block_words(const ChaChaState& s, std::uint32_t counter,
                                    std::array<std::uint32_t, 16>& out) noexcept {
    // Named locals rather than an array: every compiler keeps them in registers.
    std::uint32_t x0 = s[0];
    std::uint32_t x1 = s[1];
    std::uint32_t x2 = s[2];
    std::uint32_t x3 = s[3];
    std::uint32_t x4 = s[4];
    std::uint32_t x5 = s[5];
    std::uint32_t x6 = s[6];
    std::uint32_t x7 = s[7];
    std::uint32_t x8 = s[8];
    std::uint32_t x9 = s[9];
    std::uint32_t x10 = s[10];
    std::uint32_t x11 = s[11];
    std::uint32_t x12 = counter;
    std::uint32_t x13 = s[13];
    std::uint32_t x14 = s[14];
    std::uint32_t x15 = s[15];
    for (int i = 0; i < 10; ++i) {
        quarter_round(x0, x4, x8, x12); // columns
        quarter_round(x1, x5, x9, x13);
        quarter_round(x2, x6, x10, x14);
        quarter_round(x3, x7, x11, x15);
        quarter_round(x0, x5, x10, x15); // diagonals
        quarter_round(x1, x6, x11, x12);
        quarter_round(x2, x7, x8, x13);
        quarter_round(x3, x4, x9, x14);
    }
    out = {x0 + s[0],     x1 + s[1],   x2 + s[2],   x3 + s[3],  x4 + s[4],   x5 + s[5],
           x6 + s[6],     x7 + s[7],   x8 + s[8],   x9 + s[9],  x10 + s[10], x11 + s[11],
           x12 + counter, x13 + s[13], x14 + s[14], x15 + s[15]};
}

void xor_portable_from(const ChaChaState& state, std::uint32_t counter, const std::byte* input,
                       std::byte* output, std::size_t blocks) noexcept {
    std::array<std::uint32_t, 16> words; // NOLINT(cppcoreguidelines-pro-type-member-init)
    for (std::size_t block = 0; block < blocks; ++block, ++counter) {
        block_words(state, counter, words);
        for (std::size_t i = 0; i < words.size(); ++i) {
            store_le(output + (4 * i), load_le<std::uint32_t>(input + (4 * i)) ^ words[i]);
        }
        input += ChaCha20::kBlockSize;
        output += ChaCha20::kBlockSize;
    }
    secure_zero_object(words);
}

void xor_portable(const ChaChaState& state, const std::byte* input, std::byte* output,
                  std::size_t blocks) noexcept {
    xor_portable_from(state, state[12], input, output, blocks);
}

// NOLINTBEGIN(portability-simd-intrinsics): the vector kernels are the point of this section

// --- SSE2: 4 blocks --------------------------------------------------------------------------

#if DEGITX_HAS_SSE2

template <int N>
DEGITX_FORCEINLINE __m128i rotl_sse2(__m128i v) noexcept {
    if constexpr (N == 16) {
        // Swapping the 16-bit halves of each word is the rotation by 16.
        return _mm_shufflehi_epi16(_mm_shufflelo_epi16(v, 0xb1), 0xb1);
    } else {
        return _mm_or_si128(_mm_slli_epi32(v, N), _mm_srli_epi32(v, 32 - N));
    }
}

DEGITX_FORCEINLINE void quarter_round_sse2(__m128i& a, __m128i& b, __m128i& c,
                                           __m128i& d) noexcept {
    a = _mm_add_epi32(a, b);
    d = rotl_sse2<16>(_mm_xor_si128(d, a));
    c = _mm_add_epi32(c, d);
    b = rotl_sse2<12>(_mm_xor_si128(b, c));
    a = _mm_add_epi32(a, b);
    d = rotl_sse2<8>(_mm_xor_si128(d, a));
    c = _mm_add_epi32(c, d);
    b = rotl_sse2<7>(_mm_xor_si128(b, c));
}

// The words 4g..4g+3 of four blocks (a, b, c, d: one word of the four blocks each) become the
// 16 bytes at offset 16g of each block, XORed into the input.
DEGITX_FORCEINLINE void store4_sse2(__m128i a, __m128i b, __m128i c, __m128i d,
                                    const std::byte* input, std::byte* output) noexcept {
    const __m128i t0 = _mm_unpacklo_epi32(a, b);
    const __m128i t1 = _mm_unpacklo_epi32(c, d);
    const __m128i t2 = _mm_unpackhi_epi32(a, b);
    const __m128i t3 = _mm_unpackhi_epi32(c, d);
    // C arrays of vectors: std::array drops their alignment attribute (GCC -Wignored-attributes).
    const __m128i rows[4] = {_mm_unpacklo_epi64(t0, t1), _mm_unpackhi_epi64(t0, t1),
                             _mm_unpacklo_epi64(t2, t3), _mm_unpackhi_epi64(t2, t3)};
    for (std::size_t k = 0; k < 4; ++k) {
        const auto* in = reinterpret_cast<const __m128i*>(input + (k * ChaCha20::kBlockSize));
        auto* out = reinterpret_cast<__m128i*>(output + (k * ChaCha20::kBlockSize));
        _mm_storeu_si128(out, _mm_xor_si128(_mm_loadu_si128(in), rows[k]));
    }
}

void xor4_sse2(const ChaChaState& s, std::uint32_t counter, const std::byte* input,
               std::byte* output) noexcept {
    const __m128i counters =
        _mm_add_epi32(_mm_set1_epi32(static_cast<int>(counter)), _mm_set_epi32(3, 2, 1, 0));
    __m128i x[16]; // NOLINT(cppcoreguidelines-pro-type-member-init): filled below
    for (std::size_t i = 0; i < 16; ++i) {
        x[i] = _mm_set1_epi32(static_cast<int>(s[i]));
    }
    x[12] = counters;
    for (int i = 0; i < 10; ++i) {
        quarter_round_sse2(x[0], x[4], x[8], x[12]);
        quarter_round_sse2(x[1], x[5], x[9], x[13]);
        quarter_round_sse2(x[2], x[6], x[10], x[14]);
        quarter_round_sse2(x[3], x[7], x[11], x[15]);
        quarter_round_sse2(x[0], x[5], x[10], x[15]);
        quarter_round_sse2(x[1], x[6], x[11], x[12]);
        quarter_round_sse2(x[2], x[7], x[8], x[13]);
        quarter_round_sse2(x[3], x[4], x[9], x[14]);
    }
    for (std::size_t i = 0; i < 16; ++i) {
        x[i] = _mm_add_epi32(x[i], i == 12 ? counters : _mm_set1_epi32(static_cast<int>(s[i])));
    }
    for (std::size_t g = 0; g < 4; ++g) {
        store4_sse2(x[(4 * g) + 0], x[(4 * g) + 1], x[(4 * g) + 2], x[(4 * g) + 3],
                    input + (16 * g), output + (16 * g));
    }
}

void xor_sse2(const ChaChaState& state, const std::byte* input, std::byte* output,
              std::size_t blocks) noexcept {
    std::uint32_t counter = state[12];
    for (; blocks >= 4; blocks -= 4, counter += 4) {
        xor4_sse2(state, counter, input, output);
        input += 4 * ChaCha20::kBlockSize;
        output += 4 * ChaCha20::kBlockSize;
    }
    xor_portable_from(state, counter, input, output, blocks);
}

#endif // DEGITX_HAS_SSE2

// --- AVX2: 8 blocks --------------------------------------------------------------------------

#if DEGITX_HAS_AVX2

template <int N>
DEGITX_TARGET_AVX2 DEGITX_FORCEINLINE __m256i rotl_avx2(__m256i v) noexcept {
    if constexpr (N == 16) {
        const __m256i bytes =
            _mm256_setr_epi8(2, 3, 0, 1, 6, 7, 4, 5, 10, 11, 8, 9, 14, 15, 12, 13, 2, 3, 0, 1, 6, 7,
                             4, 5, 10, 11, 8, 9, 14, 15, 12, 13);
        return _mm256_shuffle_epi8(v, bytes);
    } else if constexpr (N == 8) {
        const __m256i bytes =
            _mm256_setr_epi8(3, 0, 1, 2, 7, 4, 5, 6, 11, 8, 9, 10, 15, 12, 13, 14, 3, 0, 1, 2, 7, 4,
                             5, 6, 11, 8, 9, 10, 15, 12, 13, 14);
        return _mm256_shuffle_epi8(v, bytes);
    } else {
        return _mm256_or_si256(_mm256_slli_epi32(v, N), _mm256_srli_epi32(v, 32 - N));
    }
}

DEGITX_TARGET_AVX2 DEGITX_FORCEINLINE void quarter_round_avx2(__m256i& a, __m256i& b, __m256i& c,
                                                              __m256i& d) noexcept {
    a = _mm256_add_epi32(a, b);
    d = rotl_avx2<16>(_mm256_xor_si256(d, a));
    c = _mm256_add_epi32(c, d);
    b = rotl_avx2<12>(_mm256_xor_si256(b, c));
    a = _mm256_add_epi32(a, b);
    d = rotl_avx2<8>(_mm256_xor_si256(d, a));
    c = _mm256_add_epi32(c, d);
    b = rotl_avx2<7>(_mm256_xor_si256(b, c));
}

DEGITX_TARGET_AVX2 void xor8_avx2(const ChaChaState& s, std::uint32_t counter,
                                  const std::byte* input, std::byte* output) noexcept {
    const __m256i counters = _mm256_add_epi32(_mm256_set1_epi32(static_cast<int>(counter)),
                                              _mm256_setr_epi32(0, 1, 2, 3, 4, 5, 6, 7));
    __m256i x[16]; // NOLINT(cppcoreguidelines-pro-type-member-init): filled below
    for (std::size_t i = 0; i < 16; ++i) {
        x[i] = _mm256_set1_epi32(static_cast<int>(s[i]));
    }
    x[12] = counters;
    for (int i = 0; i < 10; ++i) {
        quarter_round_avx2(x[0], x[4], x[8], x[12]);
        quarter_round_avx2(x[1], x[5], x[9], x[13]);
        quarter_round_avx2(x[2], x[6], x[10], x[14]);
        quarter_round_avx2(x[3], x[7], x[11], x[15]);
        quarter_round_avx2(x[0], x[5], x[10], x[15]);
        quarter_round_avx2(x[1], x[6], x[11], x[12]);
        quarter_round_avx2(x[2], x[7], x[8], x[13]);
        quarter_round_avx2(x[3], x[4], x[9], x[14]);
    }
    for (std::size_t i = 0; i < 16; ++i) {
        x[i] =
            _mm256_add_epi32(x[i], i == 12 ? counters : _mm256_set1_epi32(static_cast<int>(s[i])));
    }
    // Per group g of four words: a 4x4 transposition inside each 128-bit lane gives, for k in
    // 0..3, the 16 bytes at offset 16g of block k (low lane) and of block k + 4 (high lane).
    __m256i rows[4][4]; // NOLINT(cppcoreguidelines-pro-type-member-init): [group][k]
    for (std::size_t g = 0; g < 4; ++g) {
        const __m256i t0 = _mm256_unpacklo_epi32(x[(4 * g) + 0], x[(4 * g) + 1]);
        const __m256i t1 = _mm256_unpacklo_epi32(x[(4 * g) + 2], x[(4 * g) + 3]);
        const __m256i t2 = _mm256_unpackhi_epi32(x[(4 * g) + 0], x[(4 * g) + 1]);
        const __m256i t3 = _mm256_unpackhi_epi32(x[(4 * g) + 2], x[(4 * g) + 3]);
        rows[g][0] = _mm256_unpacklo_epi64(t0, t1);
        rows[g][1] = _mm256_unpackhi_epi64(t0, t1);
        rows[g][2] = _mm256_unpacklo_epi64(t2, t3);
        rows[g][3] = _mm256_unpackhi_epi64(t2, t3);
    }
    // Block k is groups 0 and 1 (its first 32 bytes) and 2 and 3, from the low lanes; block
    // k + 4 the same from the high lanes.
    for (std::size_t k = 0; k < 4; ++k) {
        const __m256i halves[4] = {
            _mm256_permute2x128_si256(rows[0][k], rows[1][k], 0x20),
            _mm256_permute2x128_si256(rows[2][k], rows[3][k], 0x20),
            _mm256_permute2x128_si256(rows[0][k], rows[1][k], 0x31),
            _mm256_permute2x128_si256(rows[2][k], rows[3][k], 0x31),
        };
        const std::array<std::size_t, 4> offsets{k * 64, (k * 64) + 32, (k + 4) * 64,
                                                 ((k + 4) * 64) + 32};
        for (std::size_t h = 0; h < 4; ++h) {
            const auto* in = reinterpret_cast<const __m256i*>(input + offsets[h]);
            auto* out = reinterpret_cast<__m256i*>(output + offsets[h]);
            _mm256_storeu_si256(out, _mm256_xor_si256(_mm256_loadu_si256(in), halves[h]));
        }
    }
}

DEGITX_TARGET_AVX2 void xor_avx2(const ChaChaState& state, const std::byte* input,
                                 std::byte* output, std::size_t blocks) noexcept {
    std::uint32_t counter = state[12];
    for (; blocks >= 8; blocks -= 8, counter += 8) {
        xor8_avx2(state, counter, input, output);
        input += 8 * ChaCha20::kBlockSize;
        output += 8 * ChaCha20::kBlockSize;
    }
    if (blocks >= 4) {
        xor4_sse2(state, counter, input, output);
        blocks -= 4;
        counter += 4;
        input += 4 * ChaCha20::kBlockSize;
        output += 4 * ChaCha20::kBlockSize;
    }
    xor_portable_from(state, counter, input, output, blocks);
}

#endif // DEGITX_HAS_AVX2

// --- NEON: 4 blocks --------------------------------------------------------------------------

#if DEGITX_HAS_NEON

template <int N>
DEGITX_FORCEINLINE uint32x4_t rotl_neon(uint32x4_t v) noexcept {
    if constexpr (N == 16) {
        return vreinterpretq_u32_u16(vrev32q_u16(vreinterpretq_u16_u32(v)));
    } else {
        return vsriq_n_u32(vshlq_n_u32(v, N), v, 32 - N);
    }
}

DEGITX_FORCEINLINE void quarter_round_neon(uint32x4_t& a, uint32x4_t& b, uint32x4_t& c,
                                           uint32x4_t& d) noexcept {
    a = vaddq_u32(a, b);
    d = rotl_neon<16>(veorq_u32(d, a));
    c = vaddq_u32(c, d);
    b = rotl_neon<12>(veorq_u32(b, c));
    a = vaddq_u32(a, b);
    d = rotl_neon<8>(veorq_u32(d, a));
    c = vaddq_u32(c, d);
    b = rotl_neon<7>(veorq_u32(b, c));
}

DEGITX_FORCEINLINE void store4_neon(uint32x4_t a, uint32x4_t b, uint32x4_t c, uint32x4_t d,
                                    const std::byte* input, std::byte* output) noexcept {
    const uint32x4x2_t ab = vtrnq_u32(a, b); // a0 b0 a2 b2 | a1 b1 a3 b3
    const uint32x4x2_t cd = vtrnq_u32(c, d);
    const uint32x4_t rows[4] = {
        vcombine_u32(vget_low_u32(ab.val[0]), vget_low_u32(cd.val[0])),
        vcombine_u32(vget_low_u32(ab.val[1]), vget_low_u32(cd.val[1])),
        vcombine_u32(vget_high_u32(ab.val[0]), vget_high_u32(cd.val[0])),
        vcombine_u32(vget_high_u32(ab.val[1]), vget_high_u32(cd.val[1])),
    };
    for (std::size_t k = 0; k < 4; ++k) {
        const auto* in = reinterpret_cast<const std::uint8_t*>(input + (k * ChaCha20::kBlockSize));
        auto* out = reinterpret_cast<std::uint8_t*>(output + (k * ChaCha20::kBlockSize));
        vst1q_u8(out, veorq_u8(vld1q_u8(in), vreinterpretq_u8_u32(rows[k])));
    }
}

void xor4_neon(const ChaChaState& s, std::uint32_t counter, const std::byte* input,
               std::byte* output) noexcept {
    constexpr std::array<std::uint32_t, 4> kSteps{0, 1, 2, 3};
    const uint32x4_t counters = vaddq_u32(vdupq_n_u32(counter), vld1q_u32(kSteps.data()));
    uint32x4_t x[16]; // NOLINT(cppcoreguidelines-pro-type-member-init): filled below
    for (std::size_t i = 0; i < 16; ++i) {
        x[i] = vdupq_n_u32(s[i]);
    }
    x[12] = counters;
    for (int i = 0; i < 10; ++i) {
        quarter_round_neon(x[0], x[4], x[8], x[12]);
        quarter_round_neon(x[1], x[5], x[9], x[13]);
        quarter_round_neon(x[2], x[6], x[10], x[14]);
        quarter_round_neon(x[3], x[7], x[11], x[15]);
        quarter_round_neon(x[0], x[5], x[10], x[15]);
        quarter_round_neon(x[1], x[6], x[11], x[12]);
        quarter_round_neon(x[2], x[7], x[8], x[13]);
        quarter_round_neon(x[3], x[4], x[9], x[14]);
    }
    for (std::size_t i = 0; i < 16; ++i) {
        x[i] = vaddq_u32(x[i], i == 12 ? counters : vdupq_n_u32(s[i]));
    }
    for (std::size_t g = 0; g < 4; ++g) {
        store4_neon(x[(4 * g) + 0], x[(4 * g) + 1], x[(4 * g) + 2], x[(4 * g) + 3],
                    input + (16 * g), output + (16 * g));
    }
}

void xor_neon(const ChaChaState& state, const std::byte* input, std::byte* output,
              std::size_t blocks) noexcept {
    std::uint32_t counter = state[12];
    for (; blocks >= 4; blocks -= 4, counter += 4) {
        xor4_neon(state, counter, input, output);
        input += 4 * ChaCha20::kBlockSize;
        output += 4 * ChaCha20::kBlockSize;
    }
    xor_portable_from(state, counter, input, output, blocks);
}

#endif // DEGITX_HAS_NEON

// NOLINTEND(portability-simd-intrinsics)

// --- Selection -------------------------------------------------------------------------------

struct Implementation {
    Kernel kernel;
    const char* name;
};

Implementation select_implementation() noexcept {
#if DEGITX_HAS_AVX2
    if (degitx::detail::cpu_features().avx2) {
        return {.kernel = &xor_avx2, .name = "avx2"};
    }
#endif
#if DEGITX_HAS_SSE2
    return {.kernel = &xor_sse2, .name = "sse2"};
#elif DEGITX_HAS_NEON
    return {.kernel = &xor_neon, .name = "neon"};
#else
    return {.kernel = &xor_portable, .name = "portable"};
#endif
}

// A function-local static: other static initializers may encrypt before this translation
// unit's globals would be initialized.
const Implementation& implementation() noexcept {
    static const Implementation kImplementation = select_implementation();
    return kImplementation;
}

} // namespace

namespace detail {

void chacha20_init(ChaChaState& state, const std::byte* key, const std::byte* nonce,
                   std::uint32_t counter) noexcept {
    // "expand 32-byte k"
    state[0] = 0x61707865;
    state[1] = 0x3320646e;
    state[2] = 0x79622d32;
    state[3] = 0x6b206574;
    for (std::size_t i = 0; i < 8; ++i) {
        state[4 + i] = load_le<std::uint32_t>(key + (4 * i));
    }
    state[12] = counter;
    for (std::size_t i = 0; i < 3; ++i) {
        state[13 + i] = load_le<std::uint32_t>(nonce + (4 * i));
    }
}

void chacha20_xor(const ChaChaState& state, const std::byte* input, std::byte* output,
                  std::size_t blocks) noexcept {
    implementation().kernel(state, input, output, blocks);
}

void chacha20_keystream(const ChaChaState& state, std::byte* block) noexcept {
    std::array<std::uint32_t, 16> words; // NOLINT(cppcoreguidelines-pro-type-member-init)
    block_words(state, state[12], words);
    for (std::size_t i = 0; i < words.size(); ++i) {
        store_le(block + (4 * i), words[i]);
    }
    secure_zero_object(words);
}

void chacha20_keystream_up_to_4(const ChaChaState& state, std::byte* blocks,
                                std::size_t count) noexcept {
    DEGITX_ASSERT(count >= 1 && count <= 4);
#if DEGITX_HAS_SSE2 || DEGITX_HAS_NEON
    // Where the 4-way call starts to pay: from 2 blocks with SSE2, from 3 with NEON (on a
    // phone two scalar blocks cost less than one 4-way NEON call).
    constexpr std::size_t kVectorFrom = DEGITX_HAS_SSE2 ? 2 : 3;
    if (count >= kVectorFrom) {
        std::memset(blocks, 0, 4 * ChaCha20::kBlockSize);
#if DEGITX_HAS_SSE2
        xor4_sse2(state, state[12], blocks, blocks);
#else
        xor4_neon(state, state[12], blocks, blocks);
#endif
        return;
    }
#endif
    std::array<std::uint32_t, 16> words; // NOLINT(cppcoreguidelines-pro-type-member-init)
    for (std::size_t block = 0; block < count; ++block) {
        block_words(state, state[12] + static_cast<std::uint32_t>(block), words);
        for (std::size_t i = 0; i < words.size(); ++i) {
            store_le(blocks + (block * ChaCha20::kBlockSize) + (4 * i), words[i]);
        }
    }
    secure_zero_object(words);
}

void chacha20_xor_blocks(const std::array<std::uint32_t, 16>& state,
                         std::span<const std::byte> input, std::span<std::byte> output) noexcept {
    DEGITX_ASSERT(input.size() == output.size() && input.size() % ChaCha20::kBlockSize == 0);
    chacha20_xor(state, input.data(), output.data(), input.size() / ChaCha20::kBlockSize);
}

void chacha20_xor_blocks_portable(const std::array<std::uint32_t, 16>& state,
                                  std::span<const std::byte> input,
                                  std::span<std::byte> output) noexcept {
    DEGITX_ASSERT(input.size() == output.size() && input.size() % ChaCha20::kBlockSize == 0);
    xor_portable(state, input.data(), output.data(), input.size() / ChaCha20::kBlockSize);
}

const char* chacha20_implementation() noexcept {
    return implementation().name;
}

} // namespace detail

// --- ChaCha20 --------------------------------------------------------------------------------

ChaCha20::ChaCha20(std::span<const std::byte, kKeySize> key,
                   std::span<const std::byte, kNonceSize> nonce, std::uint32_t counter) noexcept
    : blocks_left_((std::uint64_t{1} << 32U) - counter) {
    detail::chacha20_init(state_, key.data(), nonce.data(), counter);
}

ChaCha20::~ChaCha20() {
    secure_zero_object(state_);
    secure_zero(keystream_);
}

void ChaCha20::apply(std::span<const std::byte> input, std::span<std::byte> output) noexcept {
    DEGITX_ASSERT(input.size() == output.size());
    const std::byte* in = input.data();
    std::byte* out = output.data();
    std::size_t size = input.size();

    // The rest of the block a previous call started.
    const std::size_t pending = (std::min)(size, kBlockSize - keystream_used_);
    for (std::size_t i = 0; i < pending; ++i) {
        out[i] = in[i] ^ keystream_[keystream_used_ + i];
    }
    keystream_used_ += pending;
    in += pending;
    out += pending;
    size -= pending;
    if (size == 0) {
        return;
    }

    const std::size_t blocks = size / kBlockSize;
    const std::size_t tail = size % kBlockSize;
    // Reusing keystream would be a break, not a degradation: checked in every build.
    DEGITX_CHECK(blocks + (tail != 0 ? 1U : 0U) <= blocks_left_);
    if (blocks != 0) {
        detail::chacha20_xor(state_, in, out, blocks);
        state_[12] += static_cast<std::uint32_t>(blocks);
        blocks_left_ -= blocks;
        in += blocks * kBlockSize;
        out += blocks * kBlockSize;
    }
    if (tail != 0) {
        detail::chacha20_keystream(state_, keystream_.data());
        state_[12] += 1;
        blocks_left_ -= 1;
        for (std::size_t i = 0; i < tail; ++i) {
            out[i] = in[i] ^ keystream_[i];
        }
        keystream_used_ = tail;
    }
}

} // namespace degitx::crypto
