#pragma once

// The vocabulary of socket I/O: byte buffers and the outcome of a non-blocking call.

#include <cstddef>
#include <span>

namespace degitx::net {

using ConstBuffer = std::span<const std::byte>;
using MutableBuffer = std::span<std::byte>;

// The most buffers one vectored call passes to the OS; more are sent by the next call. POSIX
// guarantees an IOV_MAX of at least 16; Linux and Apple allow 1024.
inline constexpr std::size_t kMaxIoBuffers = 64;

// The outcome of a non-blocking call that did not fail: `bytes` were transferred, or nothing was
// because the call would block (wait for readiness and try again). A read of 0 bytes into a
// non-empty buffer is the end of the stream.
struct IoResult {
    std::size_t bytes = 0;
    bool would_block = false;

    [[nodiscard]] static constexpr IoResult done(std::size_t bytes) noexcept {
        return {.bytes = bytes, .would_block = false};
    }
    [[nodiscard]] static constexpr IoResult blocked() noexcept {
        return {.bytes = 0, .would_block = true};
    }
};

} // namespace degitx::net
