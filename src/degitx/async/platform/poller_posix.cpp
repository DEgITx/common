// poll(2) backend for every POSIX system. Slower than epoll/kqueue with many sockets (the OS
// scans every descriptor on each wait); it exists to test the loop against a second backend.
// Wake-ups through a non-blocking self-pipe.

#include <degitx/async/platform/poller.hpp>
#include <degitx/core/scope_exit.hpp>

#include <fcntl.h>
#include <poll.h>
#include <unistd.h>

#include <array>
#include <cerrno>
#include <cstdint>
#include <memory>
#include <unordered_map>
#include <vector>

namespace degitx::async::detail {
namespace {

[[nodiscard]] short to_poll(Interest interest) noexcept {
    short events = 0;
    if (has(interest, Interest::read)) {
        events |= POLLIN;
    }
    if (has(interest, Interest::write)) {
        events |= POLLOUT;
    }
    return events;
}

[[nodiscard]] std::uint8_t from_poll(short revents) noexcept {
    std::uint8_t bits = 0;
    if ((revents & POLLIN) != 0) {
        bits |= IoEvents::kReadable;
    }
    if ((revents & POLLOUT) != 0) {
        bits |= IoEvents::kWritable;
    }
    if ((revents & (POLLERR | POLLNVAL)) != 0) {
        bits |= IoEvents::kError;
    }
    if ((revents & POLLHUP) != 0) {
        bits |= IoEvents::kHangup;
    }
    return bits;
}

[[nodiscard]] bool set_flags(int fd) noexcept {
    // NOLINTBEGIN(cppcoreguidelines-pro-type-vararg)
    const int flags = ::fcntl(fd, F_GETFL);
    return flags >= 0 && ::fcntl(fd, F_SETFL, flags | O_NONBLOCK) == 0 &&
           ::fcntl(fd, F_SETFD, FD_CLOEXEC) == 0;
    // NOLINTEND(cppcoreguidelines-pro-type-vararg)
}

class PollPoller final : public Poller {
public:
    PollPoller(int wake_read, int wake_write) : wake_write_(wake_write) {
        fds_.push_back(pollfd{.fd = wake_read, .events = POLLIN, .revents = 0});
        tokens_.push_back(0);
    }
    PollPoller(const PollPoller&) = delete;
    PollPoller& operator=(const PollPoller&) = delete;
    PollPoller(PollPoller&&) = delete;
    PollPoller& operator=(PollPoller&&) = delete;
    ~PollPoller() override {
        ::close(fds_.front().fd);
        ::close(wake_write_);
    }

    Status add(SocketHandle socket, std::uint64_t token, Interest interest) override {
        if (positions_.contains(token)) {
            return Error{Errc::already_exists, "poll: registered twice"};
        }
        positions_.emplace(token, fds_.size());
        fds_.push_back(
            pollfd{.fd = static_cast<int>(socket), .events = to_poll(interest), .revents = 0});
        tokens_.push_back(token);
        return {};
    }

    Status modify(SocketHandle /*socket*/, std::uint64_t token, Interest interest) override {
        const auto it = positions_.find(token);
        if (it == positions_.end()) {
            return Error{Errc::not_found, "poll: not registered"};
        }
        fds_[it->second].events = to_poll(interest);
        return {};
    }

    void remove(SocketHandle /*socket*/, std::uint64_t token) noexcept override {
        const auto it = positions_.find(token);
        if (it == positions_.end()) {
            return;
        }
        // Swap with the last entry: O(1), and the order of fds_ does not matter.
        const std::size_t index = it->second;
        positions_.erase(it);
        if (index + 1 != fds_.size()) {
            fds_[index] = fds_.back();
            tokens_[index] = tokens_.back();
            positions_[tokens_[index]] = index;
        }
        fds_.pop_back();
        tokens_.pop_back();
    }

    Result<std::size_t> wait(std::span<PollEvent> out, std::chrono::nanoseconds timeout) override {
        const int count =
            ::poll(fds_.data(), static_cast<nfds_t>(fds_.size()), timeout_ms(timeout));
        if (count < 0) {
            if (errno == EINTR) {
                return std::size_t{0};
            }
            return Error::from_errno(errno).with_context("poll");
        }
        if (fds_.front().revents != 0) {
            std::array<char, 64> drain{};
            while (::read(fds_.front().fd, drain.data(), drain.size()) > 0) {
            }
        }
        std::size_t produced = 0;
        for (std::size_t i = 1; i < fds_.size() && produced < out.size(); ++i) {
            if (fds_[i].revents != 0) {
                out[produced++] =
                    PollEvent{.token = tokens_[i], .events = from_poll(fds_[i].revents)};
            }
        }
        return produced;
    }

    void wake() noexcept override {
        const char byte = 1;
        // EAGAIN: the pipe is full of wake-ups already.
        [[maybe_unused]] const ssize_t written = ::write(wake_write_, &byte, 1); // GCC: not (void)
    }

    std::string_view name() const noexcept override { return "poll"; }

private:
    int wake_write_;
    std::vector<pollfd> fds_;           // [0] is the wake-up pipe
    std::vector<std::uint64_t> tokens_; // parallel to fds_
    std::unordered_map<std::uint64_t, std::size_t> positions_;
};

} // namespace

Result<std::unique_ptr<Poller>> create_poll_poller() {
    std::array<int, 2> pipe_fds{};
    if (::pipe(pipe_fds.data()) != 0) {
        return Error::from_errno(errno).with_context("pipe");
    }
    ScopeExit close_pipe([&] {
        ::close(pipe_fds[0]);
        ::close(pipe_fds[1]);
    });
    if (!set_flags(pipe_fds[0]) || !set_flags(pipe_fds[1])) {
        return Error::from_errno(errno).with_context("fcntl(pipe)");
    }
    auto poller = std::make_unique<PollPoller>(pipe_fds[0], pipe_fds[1]);
    close_pipe.release();
    return std::unique_ptr<Poller>(std::move(poller));
}

} // namespace degitx::async::detail
