#pragma once

// HMAC (RFC 2104, FIPS 198-1) over any of the hashes: Hmac<Sha256>, Hmac<Sha512>, Hmac<Sha1>.
//
//   const auto tag = crypto::Hmac<crypto::Sha256>::compute(key, message);
//
//   crypto::Hmac<crypto::Sha256> mac(key);   // incremental; one keyed object serves many
//   mac.update(header);                      // messages: finish() returns the tag and starts
//   mac.update(body);                        // the next message with the same key
//   const auto tag = mac.finish();
//
// Compare received tags with constant_time_equal(), never with ==.
//
// The key is absorbed once into two hash states (inner and outer pad), so a message costs
// only the hashing of the message plus two finishing blocks. Any key length is valid; keys
// longer than the block size are hashed first (RFC 2104). The object does not keep the key
// itself; the keyed states are wiped on destruction. Thread-safety: none; copies are
// independent.

#include <degitx/crypto/memory.hpp>

#include <algorithm>
#include <array>
#include <concepts>
#include <cstddef>
#include <span>
#include <string_view>
#include <type_traits>

namespace degitx::crypto {

// What Hmac and hkdf need from a hash: Sha1, Sha256 and Sha512 model it.
template <class H>
concept HashFunction =
    std::is_trivially_copyable_v<H> && std::default_initializable<H> && (H::kDigestSize > 0) &&
    (H::kBlockSize >= H::kDigestSize) && requires(H hash, std::span<const std::byte> data) {
        hash.update(data);
        { hash.finish() } -> std::same_as<typename H::Digest>;
        { H::hash(data) } -> std::same_as<typename H::Digest>;
    };

template <HashFunction Hash>
class Hmac {
public:
    static constexpr std::size_t kDigestSize = Hash::kDigestSize;
    static constexpr std::size_t kBlockSize = Hash::kBlockSize;
    using Digest = typename Hash::Digest;

    explicit Hmac(std::span<const std::byte> key) noexcept {
        std::array<std::byte, kBlockSize> pad{};
        if (key.size() > kBlockSize) {
            Digest short_key = Hash::hash(key);
            std::ranges::copy(short_key, pad.begin());
            secure_zero(short_key);
        } else {
            std::ranges::copy(key, pad.begin());
        }
        for (std::byte& b : pad) {
            b ^= std::byte{0x36};
        }
        inner_start_.update(pad);
        for (std::byte& b : pad) {
            b ^= std::byte{0x36 ^ 0x5c};
        }
        outer_start_.update(pad);
        secure_zero(pad);
        inner_ = inner_start_;
    }
    explicit Hmac(std::string_view key) noexcept
        : Hmac(std::as_bytes(std::span{key.data(), key.size()})) {}

    // Copies and moves duplicate the keyed states (they live inside the object).
    Hmac(const Hmac&) noexcept = default;
    Hmac& operator=(const Hmac&) noexcept = default;
    Hmac(Hmac&&) noexcept = default;
    Hmac& operator=(Hmac&&) noexcept = default;
    ~Hmac() {
        detail::secure_zero_object(inner_start_);
        detail::secure_zero_object(outer_start_);
        detail::secure_zero_object(inner_);
    }

    void update(std::span<const std::byte> data) noexcept { inner_.update(data); }
    void update(std::string_view data) noexcept {
        inner_.update(std::as_bytes(std::span{data.data(), data.size()}));
    }

    // The tag of the message so far; the object is ready for the next message.
    [[nodiscard]] Digest finish() noexcept {
        Digest inner_digest = inner_.finish();
        Hash outer = outer_start_;
        outer.update(inner_digest);
        const Digest tag = outer.finish();
        secure_zero(inner_digest);
        detail::secure_zero_object(outer);
        inner_ = inner_start_;
        return tag;
    }

    // Drops the message so far; the key stays.
    void reset() noexcept { inner_ = inner_start_; }

    [[nodiscard]] static Digest compute(std::span<const std::byte> key,
                                        std::span<const std::byte> data) noexcept {
        Hmac mac(key);
        mac.update(data);
        return mac.finish();
    }
    [[nodiscard]] static Digest compute(std::string_view key, std::string_view data) noexcept {
        return compute(std::as_bytes(std::span{key.data(), key.size()}),
                       std::as_bytes(std::span{data.data(), data.size()}));
    }

private:
    Hash inner_start_; // after absorbing key ^ ipad
    Hash outer_start_; // after absorbing key ^ opad
    Hash inner_;       // the message in progress
};

} // namespace degitx::crypto
