#pragma once

// Poly1305 (RFC 8439 §2.5): a one-time authenticator.
//
//   const crypto::Poly1305::Tag tag = crypto::Poly1305::compute(one_time_key, message);
//
//   crypto::Poly1305 mac(one_time_key);       // incremental: any split of the message gives
//   mac.update(header);                       // the same tag
//   mac.update(body);
//   const crypto::Poly1305::Tag tag = mac.finish();
//
// A key authenticates ONE message: an attacker who sees two tags under one key can forge
// others. ChaCha20Poly1305 derives a fresh key per message; use that unless a protocol
// specifies otherwise. Compare received tags with constant_time_equal().
//
// finish() returns the tag and wipes the state: the object is spent, and using it again is a
// precondition violation (asserted). The object wipes its key on destruction and cannot be
// copied. Thread-safety: none.

#include <degitx/core/export.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace degitx::crypto {

class Poly1305 {
public:
    static constexpr std::size_t kKeySize = 32;
    static constexpr std::size_t kTagSize = 16;
    static constexpr std::size_t kBlockSize = 16;
    using Tag = std::array<std::byte, kTagSize>;

    DEGITX_API explicit Poly1305(std::span<const std::byte, kKeySize> key) noexcept;
    Poly1305(const Poly1305&) = delete;
    Poly1305& operator=(const Poly1305&) = delete;
    Poly1305(Poly1305&&) = delete;
    Poly1305& operator=(Poly1305&&) = delete;
    DEGITX_API ~Poly1305();

    DEGITX_API void update(std::span<const std::byte> data) noexcept;
    void update(std::string_view data) noexcept {
        update(std::as_bytes(std::span{data.data(), data.size()}));
    }

    [[nodiscard]] DEGITX_API Tag finish() noexcept;

    [[nodiscard]] DEGITX_API static Tag compute(std::span<const std::byte, kKeySize> key,
                                                std::span<const std::byte> data) noexcept;

private:
    // Everything key-dependent in one place, wiped in one go.
    struct State {
        // r and the accumulator h: two 64-bit words (and a few bits of h) on x64, five 26-bit
        // limbs elsewhere; s is the second half of the key, added at the end.
        std::array<std::uint64_t, 5> r{};
        std::array<std::uint64_t, 5> h{};
        std::array<std::uint64_t, 2> s{};
        std::array<std::byte, kBlockSize> buffer{};
    };
    State state_;
    std::size_t buffered_ = 0;
    bool finished_ = false;
};

namespace detail {

// The tag with each limb layout, whatever this machine uses (64-bit words on x64, 26-bit limbs
// elsewhere): tests check the two against each other, so both are exercised on every CI machine.
[[nodiscard]] DEGITX_API Poly1305::Tag poly1305_radix64(std::span<const std::byte, 32> key,
                                                        std::span<const std::byte> data) noexcept;
[[nodiscard]] DEGITX_API Poly1305::Tag poly1305_radix26(std::span<const std::byte, 32> key,
                                                        std::span<const std::byte> data) noexcept;

} // namespace detail

} // namespace degitx::crypto
