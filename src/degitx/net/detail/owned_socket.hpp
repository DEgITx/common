#pragma once

// The part every socket class shares: an owned OS socket and its readiness waits on one loop.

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
        : readiness_(std::move(other.readiness_)),
          socket_(std::exchange(other.socket_, async::kInvalidSocket)),
          loop_(std::exchange(other.loop_, nullptr)) {}
    OwnedSocket& operator=(OwnedSocket&& other) noexcept {
        if (this != &other) {
            close();
            readiness_ = std::move(other.readiness_);
            socket_ = std::exchange(other.socket_, async::kInvalidSocket);
            loop_ = std::exchange(other.loop_, nullptr);
        }
        return *this;
    }
    OwnedSocket(const OwnedSocket&) = delete;
    OwnedSocket& operator=(const OwnedSocket&) = delete;
    ~OwnedSocket() { close(); }

    // Takes `socket` (non-blocking) and prepares waits on `loop`; closes it on failure.
    [[nodiscard]] DEGITX_API static Result<OwnedSocket> create(async::EventLoop& loop,
                                                               async::SocketHandle socket);

    // Ends the waits (none may be pending) and closes the socket.
    DEGITX_API void close() noexcept;

    [[nodiscard]] bool is_open() const noexcept { return socket_ != async::kInvalidSocket; }
    [[nodiscard]] async::SocketHandle get() const noexcept { return socket_; }
    [[nodiscard]] async::EventLoop* loop() const noexcept { return loop_; }
    [[nodiscard]] async::Readiness& readiness() noexcept { return readiness_; }

private:
    async::Readiness readiness_;
    async::SocketHandle socket_ = async::kInvalidSocket;
    async::EventLoop* loop_ = nullptr;
};

} // namespace degitx::net::detail
