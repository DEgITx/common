#pragma once

// The integer form of a socket in degitx APIs: an `int` file descriptor on POSIX, a `SOCKET` on
// Windows. Public headers never include OS headers, so sockets travel as this type.

#include <cstdint>

namespace degitx::async {

using SocketHandle = std::uintptr_t;

// No socket: INVALID_SOCKET on Windows, -1 converted on POSIX.
inline constexpr SocketHandle kInvalidSocket = ~SocketHandle{0};

} // namespace degitx::async
