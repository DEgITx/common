// epoll backend (Linux, Android). Level-triggered; wake-ups through an eventfd.

#include <degitx/async/platform/poller.hpp>
#include <degitx/core/scope_exit.hpp>

#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <unistd.h>

#include <cerrno>
#include <cstdint>
#include <limits>
#include <memory>
#include <vector>

namespace degitx::async::detail {
namespace {

constexpr std::uint64_t kWakeToken = std::numeric_limits<std::uint64_t>::max();

[[nodiscard]] int to_fd(SocketHandle socket) noexcept {
    return static_cast<int>(socket);
}

[[nodiscard]] std::uint32_t to_epoll(Interest interest) noexcept {
    std::uint32_t events = 0;
    if (has(interest, Interest::read)) {
        events |= EPOLLIN;
    }
    if (has(interest, Interest::write)) {
        events |= EPOLLOUT;
    }
    return events; // EPOLLERR and EPOLLHUP are always reported
}

[[nodiscard]] std::uint8_t from_epoll(std::uint32_t events) noexcept {
    std::uint8_t bits = 0;
    if ((events & EPOLLIN) != 0) {
        bits |= IoEvents::kReadable;
    }
    if ((events & EPOLLOUT) != 0) {
        bits |= IoEvents::kWritable;
    }
    if ((events & EPOLLERR) != 0) {
        bits |= IoEvents::kError;
    }
    if ((events & EPOLLHUP) != 0) {
        bits |= IoEvents::kHangup;
    }
    return bits;
}

class EpollPoller final : public Poller {
public:
    EpollPoller(int epoll_fd, int event_fd) noexcept : epoll_fd_(epoll_fd), event_fd_(event_fd) {}
    EpollPoller(const EpollPoller&) = delete;
    EpollPoller& operator=(const EpollPoller&) = delete;
    EpollPoller(EpollPoller&&) = delete;
    EpollPoller& operator=(EpollPoller&&) = delete;
    ~EpollPoller() override {
        ::close(event_fd_);
        ::close(epoll_fd_);
    }

    Status add(SocketHandle socket, std::uint64_t token, Interest interest) override {
        return control(EPOLL_CTL_ADD, socket, token, interest, "epoll_ctl(ADD)");
    }

    Status modify(SocketHandle socket, std::uint64_t token, Interest interest) override {
        return control(EPOLL_CTL_MOD, socket, token, interest, "epoll_ctl(MOD)");
    }

    void remove(SocketHandle socket, std::uint64_t /*token*/) noexcept override {
        // Fails only if the descriptor was closed first, which removed it already.
        ::epoll_ctl(epoll_fd_, EPOLL_CTL_DEL, to_fd(socket), nullptr);
    }

    Result<std::size_t> wait(std::span<PollEvent> out, std::chrono::nanoseconds timeout) override {
        if (raw_.size() < out.size()) {
            raw_.resize(out.size());
        }
        const int count =
            ::epoll_wait(epoll_fd_, raw_.data(), static_cast<int>(out.size()), timeout_ms(timeout));
        if (count < 0) {
            if (errno == EINTR) {
                return std::size_t{0};
            }
            return Error::from_errno(errno).with_context("epoll_wait");
        }
        std::size_t produced = 0;
        for (int i = 0; i < count; ++i) {
            const epoll_event& event = raw_[static_cast<std::size_t>(i)];
            if (event.data.u64 == kWakeToken) {
                std::uint64_t value = 0;
                // Ignored: the eventfd is drained either way. (GCC ignores a cast to void
                // for warn_unused_result.)
                [[maybe_unused]] const ssize_t drained = ::read(event_fd_, &value, sizeof(value));
                continue;
            }
            out[produced++] =
                PollEvent{.token = event.data.u64, .events = from_epoll(event.events)};
        }
        return produced;
    }

    void wake() noexcept override {
        const std::uint64_t one = 1;
        // EAGAIN means the counter is already non-zero: a wake-up is pending anyway.
        [[maybe_unused]] const ssize_t written = ::write(event_fd_, &one, sizeof(one));
    }

    std::string_view name() const noexcept override { return "epoll"; }

private:
    Status control(int operation, SocketHandle socket, std::uint64_t token, Interest interest,
                   std::string_view what) const noexcept {
        epoll_event event{};
        event.events = to_epoll(interest);
        event.data.u64 = token;
        if (::epoll_ctl(epoll_fd_, operation, to_fd(socket), &event) != 0) {
            return Error::from_errno(errno).with_context("{}", what);
        }
        return {};
    }

    int epoll_fd_;
    int event_fd_;
    std::vector<epoll_event> raw_;
};

} // namespace

Result<std::unique_ptr<Poller>> create_native_poller() {
    const int epoll_fd = ::epoll_create1(EPOLL_CLOEXEC);
    if (epoll_fd < 0) {
        return Error::from_errno(errno).with_context("epoll_create1");
    }
    ScopeExit close_epoll([&] { ::close(epoll_fd); });
    const int event_fd = ::eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
    if (event_fd < 0) {
        return Error::from_errno(errno).with_context("eventfd");
    }
    ScopeExit close_event([&] { ::close(event_fd); });
    epoll_event event{};
    event.events = EPOLLIN;
    event.data.u64 = kWakeToken;
    if (::epoll_ctl(epoll_fd, EPOLL_CTL_ADD, event_fd, &event) != 0) {
        return Error::from_errno(errno).with_context("epoll_ctl(ADD eventfd)");
    }
    close_epoll.release();
    close_event.release();
    return std::unique_ptr<Poller>(std::make_unique<EpollPoller>(epoll_fd, event_fd));
}

} // namespace degitx::async::detail
