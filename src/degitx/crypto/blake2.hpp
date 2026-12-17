#pragma once

// BLAKE2s and BLAKE2b (RFC 7693): hashes, and MACs when keyed.
//
//   const crypto::Blake2s::Digest digest = crypto::Blake2s::hash("abc");
//
//   crypto::Blake2b hash;                     // incremental, as the SHA classes
//   hash.update(header);
//   hash.update(body);
//   const crypto::Blake2b::Digest digest = hash.finish();
//
//   const auto tag = crypto::Blake2s::mac(key, message);   // keyed: a MAC, no HMAC needed
//
//   crypto::Blake2s short_hash({}, 16);       // 16-byte digest (a different hash, not a
//   short_hash.update(data);                  // truncation: the length is a parameter)
//   std::array<std::byte, 16> out;
//   short_hash.finish(out);
//
// BLAKE2s works on 32-bit words (fast everywhere, 32-byte digest at most), BLAKE2b on 64-bit
// words (faster on 64-bit CPUs, 64-byte digest at most).
//
// The shape is that of the SHA classes (and they model HashFunction, so Hmac<Blake2s> and
// hkdf<Blake2s> work, as Noise's BLAKE2 suites need): finish() returns the digest and starts the
// next message with the same key and length; objects are small and trivially copyable, and a copy
// forks the computation. A keyed object holds its key until it is destroyed, and like the SHA
// classes it does not wipe itself: wipe one with a secret key with secure_zero_object(). mac()
// wipes what it used. Thread-safety: none (one object per thread).

#include <degitx/core/export.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace degitx::crypto {

class Blake2s {
public:
    static constexpr std::size_t kDigestSize = 32; // the default and the maximum
    static constexpr std::size_t kBlockSize = 64;
    static constexpr std::size_t kMaxKeySize = 32;
    using Digest = std::array<std::byte, kDigestSize>;

    Blake2s() noexcept { reset(); }

    // A keyed hash (a MAC) when `key` is not empty, with a digest of `digest_size` bytes.
    // Requires key.size() <= kMaxKeySize and 1 <= digest_size <= kDigestSize (asserted).
    DEGITX_API explicit Blake2s(std::span<const std::byte> key,
                                std::size_t digest_size = kDigestSize) noexcept;

    DEGITX_API void update(std::span<const std::byte> data) noexcept;
    void update(std::string_view data) noexcept {
        update(std::as_bytes(std::span{data.data(), data.size()}));
    }

    // The digest; requires digest_size() == kDigestSize. The object starts the next message.
    [[nodiscard]] DEGITX_API Digest finish() noexcept;
    // Writes the digest of digest_size() bytes; requires out.size() == digest_size().
    DEGITX_API void finish(std::span<std::byte> out) noexcept;

    // Starts a new message, dropping what was absorbed; the key and digest size stay.
    DEGITX_API void reset() noexcept;

    [[nodiscard]] std::size_t digest_size() const noexcept { return digest_size_; }

    [[nodiscard]] DEGITX_API static Digest hash(std::span<const std::byte> data) noexcept;
    [[nodiscard]] static Digest hash(std::string_view data) noexcept {
        return hash(std::as_bytes(std::span{data.data(), data.size()}));
    }
    // The keyed hash of `data`: a 32-byte MAC. Requires key.size() <= kMaxKeySize.
    [[nodiscard]] DEGITX_API static Digest mac(std::span<const std::byte> key,
                                               std::span<const std::byte> data) noexcept;

private:
    std::array<std::uint32_t, 8> state_{};
    std::uint64_t length_ = 0; // bytes compressed so far (the counter t)
    std::size_t buffered_ = 0; // bytes waiting in buffer_; a full block waits for the next byte
    std::array<std::byte, kBlockSize> buffer_{};
    std::array<std::byte, kMaxKeySize> key_{};
    std::uint8_t key_size_ = 0;
    std::uint8_t digest_size_ = kDigestSize;
};

class Blake2b {
public:
    static constexpr std::size_t kDigestSize = 64; // the default and the maximum
    static constexpr std::size_t kBlockSize = 128;
    static constexpr std::size_t kMaxKeySize = 64;
    using Digest = std::array<std::byte, kDigestSize>;

    Blake2b() noexcept { reset(); }

    // As Blake2s: key.size() <= kMaxKeySize, 1 <= digest_size <= kDigestSize (asserted).
    DEGITX_API explicit Blake2b(std::span<const std::byte> key,
                                std::size_t digest_size = kDigestSize) noexcept;

    DEGITX_API void update(std::span<const std::byte> data) noexcept;
    void update(std::string_view data) noexcept {
        update(std::as_bytes(std::span{data.data(), data.size()}));
    }

    [[nodiscard]] DEGITX_API Digest finish() noexcept;
    DEGITX_API void finish(std::span<std::byte> out) noexcept;

    DEGITX_API void reset() noexcept;

    [[nodiscard]] std::size_t digest_size() const noexcept { return digest_size_; }

    [[nodiscard]] DEGITX_API static Digest hash(std::span<const std::byte> data) noexcept;
    [[nodiscard]] static Digest hash(std::string_view data) noexcept {
        return hash(std::as_bytes(std::span{data.data(), data.size()}));
    }
    [[nodiscard]] DEGITX_API static Digest mac(std::span<const std::byte> key,
                                               std::span<const std::byte> data) noexcept;

private:
    std::array<std::uint64_t, 8> state_{};
    std::uint64_t length_ = 0; // bytes compressed so far (the low half of the counter t)
    std::size_t buffered_ = 0;
    std::array<std::byte, kBlockSize> buffer_{};
    std::array<std::byte, kMaxKeySize> key_{};
    std::uint8_t key_size_ = 0;
    std::uint8_t digest_size_ = kDigestSize;
};

} // namespace degitx::crypto
