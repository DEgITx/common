#pragma once

// HKDF (RFC 5869): derives keys from input keying material, over any HashFunction.
//
//   std::array<std::byte, 32> key;
//   DEGITX_TRY(crypto::hkdf<crypto::Sha256>(salt, shared_secret, info, key));
//
//   hkdf_extract   PRK = HMAC(salt, ikm). An empty salt means HashLen zero bytes (RFC 5869 §2.2;
//                  HMAC pads both to the same key block).
//   hkdf_expand    fills `out` with T(1) | T(2) | ..., T(i) = HMAC(PRK, T(i-1) | info | i).
//                  At most 255 * HashLen bytes: a longer `out` is Errc::invalid_argument and
//                  nothing is written. `prk` should be at least HashLen bytes (RFC 5869 §2.3);
//                  shorter ones are accepted, as HMAC accepts any key.
//   hkdf           extract, then expand; the PRK is wiped.
//
// `out` must not overlap the inputs. Intermediate secrets are wiped. Thread-safe (no state).

#include <degitx/core/error.hpp>
#include <degitx/core/result.hpp>
#include <degitx/crypto/hmac.hpp>
#include <degitx/crypto/memory.hpp>

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <span>

namespace degitx::crypto {

template <HashFunction Hash>
[[nodiscard]] typename Hash::Digest hkdf_extract(std::span<const std::byte> salt,
                                                 std::span<const std::byte> ikm) noexcept {
    return Hmac<Hash>::compute(salt, ikm);
}

template <HashFunction Hash>
[[nodiscard]] Status hkdf_expand(std::span<const std::byte> prk, std::span<const std::byte> info,
                                 std::span<std::byte> out) {
    constexpr std::size_t kMaxOutput = 255 * Hash::kDigestSize;
    if (out.size() > kMaxOutput) {
        return Error{Errc::invalid_argument, "hkdf_expand: output longer than 255 hash lengths"};
    }
    Hmac<Hash> mac(prk);
    typename Hash::Digest block{};
    std::size_t written = 0;
    for (unsigned counter = 1; written < out.size(); ++counter) {
        if (counter > 1) {
            mac.update(block);
        }
        mac.update(info);
        const std::byte index{static_cast<unsigned char>(counter)};
        mac.update(std::span{&index, 1});
        block = mac.finish();
        const std::size_t take = (std::min)(block.size(), out.size() - written);
        std::memcpy(out.data() + written, block.data(), take);
        written += take;
    }
    secure_zero(block);
    return {};
}

template <HashFunction Hash>
[[nodiscard]] Status hkdf(std::span<const std::byte> salt, std::span<const std::byte> ikm,
                          std::span<const std::byte> info, std::span<std::byte> out) {
    typename Hash::Digest prk = hkdf_extract<Hash>(salt, ikm);
    Status status = hkdf_expand<Hash>(prk, info, out);
    secure_zero(prk);
    return status;
}

} // namespace degitx::crypto
