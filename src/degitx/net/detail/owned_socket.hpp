#pragma once

// The part every socket class shares: an owned OS socket, and how its owner learns that it is
// ready on one loop: tasks wait through a Readiness, or a callback watches the socket. One at a
// time, so the socket has a single registration with the loop.

#include <degitx/async/event_loop.hpp>
#include <degitx/async/readiness.hpp>
#include <degitx/async/socket_handle.hpp>
#include <degitx/core/export.hpp>
#include <degitx/core/result.hpp>

#include <utility>

namespace degitx::net::detail {

class OwnedSocket {
public:
    OwnedSocket() noexcept = default;
    OwnedSocket(OwnedSocket&& other) noexcept
        : watch_(std::move(other.watch_)),
          readiness_(std::move(other.readiness_)),
          socket_(std::exchange(other.socket_, async::kInvalidSocket)),
          loop_(std::exchange(other.loop_, nullptr)) {}
    OwnedSocket& operator=(OwnedSocket&& other) noexcept {
        if (this != &other) {
            close();
            watch_ = std::move(other.watch_);
            readiness_ = std::move(other.readiness_);
            socket_ = std::exchange(other.socket_, async::kInvalidSocket);
            loop_ = std::exchange(other.loop_, nullptr);
        }
        return *this;
    }
    OwnedSocket(const OwnedSocket&) = delete;
    OwnedSocket& operator=(const OwnedSocket&) = delete;
    ~OwnedSocket() { close(); }

    // Takes `socket` (non-blocking) for use on `loop`. Errc::invalid_argument for no socket.
    [[nodiscard]] DEGITX_API static Result<OwnedSocket> create(async::EventLoop& loop,
                                                               async::SocketHandle socket);

    // Ends the watch and the waits (none may be pending) and closes the socket.
    DEGITX_API void close() noexcept;

    [[nodiscard]] bool is_open() const noexcept { return socket_ != async::kInvalidSocket; }
    [[nodiscard]] async::SocketHandle get() const noexcept { return socket_; }
    [[nodiscard]] async::EventLoop* loop() const noexcept { return loop_; }

    // For tasks; created by the first wait. DEGITX_CHECK: no callback watches the socket.
    [[nodiscard]] DEGITX_API async::Readiness& readiness();

    // For callbacks; see TcpSocket::watch. DEGITX_CHECK: no task waits on the socket.
    [[nodiscard]] DEGITX_API Status watch(async::Interest interest,
                                          async::EventLoop::IoCallback callback);
    [[nodiscard]] DEGITX_API Status set_interest(async::Interest interest);
    void unwatch() noexcept { watch_.reset(); }

private:
    async::Watch watch_;
    async::Readiness readiness_;
    async::SocketHandle socket_ = async::kInvalidSocket;
    async::EventLoop* loop_ = nullptr;
};

} // namespace degitx::net::detail
