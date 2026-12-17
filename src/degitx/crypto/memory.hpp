#pragma once

// Handling secrets in memory.
//
//   secure_zero           overwrites bytes with zeros; the compiler may not drop the stores even
//                         when the memory is never read again (a plain memset before free or
//                         at the end of a scope may legally vanish).
//   secure_zero_object    the same for a trivially copyable object (a hash state, a keyed
//                         BLAKE2 object);
//   constant_time_equal   compares two byte strings in time that depends only on their length,
//                         not on where they differ: use it for MACs, tokens and password hashes.
//                         Lengths are not secret: different lengths return false at once.
//
// Thread-safe (no shared state); no allocation.

#include <degitx/core/export.hpp>

#include <cstddef>
#include <span>
#include <type_traits>

namespace degitx::crypto {

DEGITX_API void secure_zero(std::span<std::byte> data) noexcept;

[[nodiscard]] DEGITX_API bool constant_time_equal(std::span<const std::byte> a,
                                                  std::span<const std::byte> b) noexcept;

// Wipes a trivially copyable object in place: a hash state, a keyed BLAKE2 object.
template <class T>
    requires std::is_trivially_copyable_v<T>
void secure_zero_object(T& object) noexcept {
    secure_zero(std::as_writable_bytes(std::span{&object, 1}));
}

} // namespace degitx::crypto
