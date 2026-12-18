// BLAKE2s and BLAKE2b, written from RFC 7693. One template serves both: they differ only in the
// word size, the rotation counts, the number of rounds and the initial values.

#include <degitx/core/assert.hpp>
#include <degitx/core/compiler.hpp>
#include <degitx/core/endian.hpp>
#include <degitx/crypto/blake2.hpp>
#include <degitx/crypto/memory.hpp>

#include <bit>
#include <cstring>
#include <utility>

namespace degitx::crypto {
namespace {

// The message schedule (RFC 7693 §2.7): row r % 10 permutes the message words in round r.
constexpr std::array<std::array<std::uint8_t, 16>, 10> kSigma{{
    {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15},
    {14, 10, 4, 8, 9, 15, 13, 6, 1, 12, 0, 2, 11, 7, 5, 3},
    {11, 8, 12, 0, 5, 2, 15, 13, 10, 14, 3, 6, 7, 1, 9, 4},
    {7, 9, 3, 1, 13, 12, 11, 14, 2, 6, 5, 10, 4, 0, 15, 8},
    {9, 0, 5, 7, 2, 4, 10, 15, 14, 1, 11, 12, 6, 8, 3, 13},
    {2, 12, 6, 10, 0, 11, 8, 3, 4, 13, 7, 5, 15, 14, 1, 9},
    {12, 5, 1, 15, 14, 13, 4, 10, 0, 7, 6, 3, 9, 2, 8, 11},
    {13, 11, 7, 14, 12, 1, 3, 9, 5, 0, 15, 4, 8, 6, 2, 10},
    {6, 15, 14, 9, 11, 3, 0, 8, 12, 2, 13, 7, 1, 4, 10, 5},
    {10, 2, 8, 4, 7, 6, 1, 5, 15, 11, 9, 14, 3, 12, 13, 0},
}};

struct Blake2sParams {
    using Word = std::uint32_t;
    static constexpr std::size_t kBlockSize = Blake2s::kBlockSize;
    static constexpr std::size_t kRounds = 10;
    static constexpr std::array<int, 4> kRotations{16, 12, 8, 7};
    // The SHA-256 initial values (RFC 7693 §2.6).
    static constexpr std::array<Word, 8> kIv{0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                                             0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
};

struct Blake2bParams {
    using Word = std::uint64_t;
    static constexpr std::size_t kBlockSize = Blake2b::kBlockSize;
    static constexpr std::size_t kRounds = 12;
    static constexpr std::array<int, 4> kRotations{32, 24, 16, 63};
    // The SHA-512 initial values.
    static constexpr std::array<Word, 8> kIv{
        0x6a09e667f3bcc908, 0xbb67ae8584caa73b, 0x3c6ef372fe94f82b, 0xa54ff53a5f1d36f1,
        0x510e527fade682d1, 0x9b05688c2b3e6c1f, 0x1f83d9abfb41bd6b, 0x5be0cd19137e2179};
};

// The mixing function G (RFC 7693 §3.1).
template <class P>
DEGITX_FORCEINLINE void mix(typename P::Word& a, typename P::Word& b, typename P::Word& c,
                            typename P::Word& d, typename P::Word x, typename P::Word y) noexcept {
    a = a + b + x;
    d = std::rotr(d ^ a, P::kRotations[0]);
    c = c + d;
    b = std::rotr(b ^ c, P::kRotations[1]);
    a = a + b + y;
    d = std::rotr(d ^ a, P::kRotations[2]);
    c = c + d;
    b = std::rotr(b ^ c, P::kRotations[3]);
}

// The working vector as sixteen named words: MSVC keeps an array of them in memory, which made
// BLAKE2b half as fast as with these.
template <class P>
struct Vector {
    typename P::Word v0, v1, v2, v3, v4, v5, v6, v7, v8, v9, v10, v11, v12, v13, v14, v15;
};

// One round, with its message permutation known at compile time: the message words are picked
// by constant indices, so nothing is looked up while hashing.
template <class P, std::size_t Round>
DEGITX_FORCEINLINE void round(Vector<P>& v, const std::array<typename P::Word, 16>& m) noexcept {
    constexpr const std::array<std::uint8_t, 16>& kRow = kSigma[Round % 10];
    mix<P>(v.v0, v.v4, v.v8, v.v12, m[kRow[0]], m[kRow[1]]);
    mix<P>(v.v1, v.v5, v.v9, v.v13, m[kRow[2]], m[kRow[3]]);
    mix<P>(v.v2, v.v6, v.v10, v.v14, m[kRow[4]], m[kRow[5]]);
    mix<P>(v.v3, v.v7, v.v11, v.v15, m[kRow[6]], m[kRow[7]]);
    mix<P>(v.v0, v.v5, v.v10, v.v15, m[kRow[8]], m[kRow[9]]);
    mix<P>(v.v1, v.v6, v.v11, v.v12, m[kRow[10]], m[kRow[11]]);
    mix<P>(v.v2, v.v7, v.v8, v.v13, m[kRow[12]], m[kRow[13]]);
    mix<P>(v.v3, v.v4, v.v9, v.v14, m[kRow[14]], m[kRow[15]]);
}

template <class P, std::size_t... Rounds>
DEGITX_FORCEINLINE void all_rounds(Vector<P>& v, const std::array<typename P::Word, 16>& m,
                                   std::index_sequence<Rounds...> /*rounds*/) noexcept {
    (round<P, Rounds>(v, m), ...);
}

// The compression function F (RFC 7693 §3.2) over `count` blocks at `blocks`. `counter` is the
// message length up to the end of the first block (the counter t; the last block counts only
// its message bytes). `last` marks the final block (count is 1 then).
template <class P>
void compress(std::array<typename P::Word, 8>& h, const std::byte* blocks, std::size_t count,
              std::uint64_t counter, bool last) noexcept {
    using Word = typename P::Word;
    for (std::size_t block = 0; block < count;
         ++block, blocks += P::kBlockSize, counter += P::kBlockSize) {
        std::array<Word, 16> m; // NOLINT(cppcoreguidelines-pro-type-member-init): filled below
        for (std::size_t i = 0; i < m.size(); ++i) {
            m[i] = read_le<Word>(blocks + (i * sizeof(Word)));
        }
        // BLAKE2s: the counter's high half; BLAKE2b: the high 64 bits of its 128-bit counter,
        // which stay zero.
        const Word v13 =
            sizeof(Word) == 4 ? P::kIv[5] ^ static_cast<Word>(counter >> 32U) : P::kIv[5];
        Vector<P> v{h[0],
                    h[1],
                    h[2],
                    h[3],
                    h[4],
                    h[5],
                    h[6],
                    h[7],
                    P::kIv[0],
                    P::kIv[1],
                    P::kIv[2],
                    P::kIv[3],
                    P::kIv[4] ^ static_cast<Word>(counter),
                    v13,
                    last ? static_cast<Word>(~P::kIv[6]) : P::kIv[6],
                    P::kIv[7]};
        all_rounds<P>(v, m, std::make_index_sequence<P::kRounds>{});
        h[0] ^= v.v0 ^ v.v8;
        h[1] ^= v.v1 ^ v.v9;
        h[2] ^= v.v2 ^ v.v10;
        h[3] ^= v.v3 ^ v.v11;
        h[4] ^= v.v4 ^ v.v12;
        h[5] ^= v.v5 ^ v.v13;
        h[6] ^= v.v6 ^ v.v14;
        h[7] ^= v.v7 ^ v.v15;
    }
}

template <class P, class Buffer>
void absorb(std::array<typename P::Word, 8>& h, std::uint64_t& length, std::size_t& buffered,
            Buffer& buffer, std::span<const std::byte> data) noexcept {
    // An empty span may carry a null pointer, which memcpy must not get even for zero bytes.
    if (data.empty()) {
        return;
    }
    const std::byte* input = data.data();
    std::size_t size = data.size();
    // A full block is compressed only once more input follows: the last block is compressed
    // differently, and it is not known to be the last until finish().
    if (size > P::kBlockSize - buffered) {
        const std::size_t fill = P::kBlockSize - buffered;
        std::memcpy(buffer.data() + buffered, input, fill);
        length += P::kBlockSize;
        compress<P>(h, buffer.data(), 1, length, false);
        buffered = 0;
        input += fill;
        size -= fill;
        // Whole blocks straight from the input, all but one that ends the input.
        if (size > P::kBlockSize) {
            const std::size_t blocks = (size - 1) / P::kBlockSize;
            compress<P>(h, input, blocks, length + P::kBlockSize, false);
            length += blocks * P::kBlockSize;
            input += blocks * P::kBlockSize;
            size -= blocks * P::kBlockSize;
        }
    }
    std::memcpy(buffer.data() + buffered, input, size);
    buffered += size;
}

template <class P, class Buffer>
void finish_into(std::array<typename P::Word, 8>& h, std::uint64_t length, std::size_t buffered,
                 Buffer& buffer, std::span<std::byte> out) noexcept {
    using Word = typename P::Word;
    std::memset(buffer.data() + buffered, 0, P::kBlockSize - buffered);
    compress<P>(h, buffer.data(), 1, length + buffered, true);
    secure_zero(buffer);
    std::array<std::byte, 8 * sizeof(Word)> digest{};
    for (std::size_t i = 0; i < h.size(); ++i) {
        write_le(digest.data() + (i * sizeof(Word)), h[i]);
    }
    std::memcpy(out.data(), digest.data(), out.size());
    secure_zero(digest);
}

template <class P, class Key>
void start(std::array<typename P::Word, 8>& h, std::uint64_t& length, std::size_t& buffered,
           std::array<std::byte, P::kBlockSize>& buffer, const Key& key, std::size_t key_size,
           std::size_t digest_size) noexcept {
    h = P::kIv;
    // The parameter block (RFC 7693 §2.5): digest length, key length, fanout 1, depth 1.
    h[0] ^= 0x01010000U ^ (static_cast<typename P::Word>(key_size) << 8U) ^
            static_cast<typename P::Word>(digest_size);
    length = 0;
    buffer.fill(std::byte{0});
    buffered = 0;
    // A key is the first block, zero-padded (RFC 7693 §3.3).
    if (key_size != 0) {
        std::memcpy(buffer.data(), key.data(), key_size);
        buffered = P::kBlockSize;
    }
}

} // namespace

// --- BLAKE2s ---------------------------------------------------------------------------------

Blake2s::Blake2s(std::span<const std::byte> key, std::size_t digest_size) noexcept {
    DEGITX_ASSERT(key.size() <= kMaxKeySize);
    DEGITX_ASSERT(digest_size >= 1 && digest_size <= kDigestSize);
    if (!key.empty()) {
        std::memcpy(key_.data(), key.data(), key.size());
    }
    key_size_ = static_cast<std::uint8_t>(key.size());
    digest_size_ = static_cast<std::uint8_t>(digest_size);
    reset();
}

void Blake2s::update(std::span<const std::byte> data) noexcept {
    absorb<Blake2sParams>(state_, length_, buffered_, buffer_, data);
}

Blake2s::Digest Blake2s::finish() noexcept {
    DEGITX_ASSERT(digest_size_ == kDigestSize);
    Digest digest; // NOLINT(cppcoreguidelines-pro-type-member-init)
    finish(digest);
    return digest;
}

void Blake2s::finish(std::span<std::byte> out) noexcept {
    DEGITX_ASSERT(out.size() == digest_size_);
    finish_into<Blake2sParams>(state_, length_, buffered_, buffer_, out);
    reset();
}

void Blake2s::reset() noexcept {
    start<Blake2sParams>(state_, length_, buffered_, buffer_, key_, key_size_, digest_size_);
}

Blake2s::Digest Blake2s::hash(std::span<const std::byte> data) noexcept {
    Blake2s hasher;
    hasher.update(data);
    return hasher.finish();
}

Blake2s::Digest Blake2s::mac(std::span<const std::byte> key,
                             std::span<const std::byte> data) noexcept {
    Blake2s hasher(key);
    hasher.update(data);
    const Digest digest = hasher.finish();
    secure_zero_object(hasher);
    return digest;
}

// --- BLAKE2b ---------------------------------------------------------------------------------

Blake2b::Blake2b(std::span<const std::byte> key, std::size_t digest_size) noexcept {
    DEGITX_ASSERT(key.size() <= kMaxKeySize);
    DEGITX_ASSERT(digest_size >= 1 && digest_size <= kDigestSize);
    if (!key.empty()) {
        std::memcpy(key_.data(), key.data(), key.size());
    }
    key_size_ = static_cast<std::uint8_t>(key.size());
    digest_size_ = static_cast<std::uint8_t>(digest_size);
    reset();
}

void Blake2b::update(std::span<const std::byte> data) noexcept {
    absorb<Blake2bParams>(state_, length_, buffered_, buffer_, data);
}

Blake2b::Digest Blake2b::finish() noexcept {
    DEGITX_ASSERT(digest_size_ == kDigestSize);
    Digest digest; // NOLINT(cppcoreguidelines-pro-type-member-init)
    finish(digest);
    return digest;
}

void Blake2b::finish(std::span<std::byte> out) noexcept {
    DEGITX_ASSERT(out.size() == digest_size_);
    finish_into<Blake2bParams>(state_, length_, buffered_, buffer_, out);
    reset();
}

void Blake2b::reset() noexcept {
    start<Blake2bParams>(state_, length_, buffered_, buffer_, key_, key_size_, digest_size_);
}

Blake2b::Digest Blake2b::hash(std::span<const std::byte> data) noexcept {
    Blake2b hasher;
    hasher.update(data);
    return hasher.finish();
}

Blake2b::Digest Blake2b::mac(std::span<const std::byte> key,
                             std::span<const std::byte> data) noexcept {
    Blake2b hasher(key);
    hasher.update(data);
    const Digest digest = hasher.finish();
    secure_zero_object(hasher);
    return digest;
}

} // namespace degitx::crypto
