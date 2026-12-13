// kqueue backend (macOS, iOS). Level-triggered (no EV_CLEAR); wake-ups through EVFILT_USER.

#include <degitx/async/platform/poller.hpp>
#include <degitx/core/scope_exit.hpp>

#include <fcntl.h>
#include <sys/event.h>
#include <sys/time.h>
#include <sys/types.h>
#include <unistd.h>

#include <array>
#include <cerrno>
#include <cstdint>
#include <memory>
#include <vector>

namespace degitx::async::detail {
namespace {

constexpr std::uintptr_t kWakeIdent = 0;

[[nodiscard]] int to_fd(SocketHandle socket) noexcept {
    return static_cast<int>(socket);
}

[[nodiscard]] void* to_udata(std::uint64_t token) noexcept {
    return reinterpret_cast<void*>(
        static_cast<std::uintptr_t>(token)); // NOLINT(performance-no-int-to-ptr)
}

[[nodiscard]] std::uint64_t from_udata(void* udata) noexcept {
    return reinterpret_cast<std::uintptr_t>(udata);
}

// One kevent change per filter. Read and write are separate filters in kqueue; each reports
// separately, and the loop merges the reports of one registration.
[[nodiscard]] struct kevent change(int fd, std::int16_t filter, std::uint16_t flags,
                                   std::uint64_t token) noexcept {
    struct kevent event{};
    EV_SET(&event, fd, filter, flags | EV_RECEIPT, 0, 0, to_udata(token));
    return event;
}

[[nodiscard]] std::uint8_t from_kevent(const struct kevent& event) noexcept {
    std::uint8_t bits = 0;
    const bool eof = (event.flags & EV_EOF) != 0;
    if (event.filter == EVFILT_READ) {
        bits |= IoEvents::kReadable; // EV_EOF on read: the peer's end of stream, read to see it
    } else if (event.filter == EVFILT_WRITE) {
        bits |= IoEvents::kWritable;
        if (eof) {
            // Nothing more can be sent: closed, reset, or a failed connect, which kqueue reports
            // as nothing but this (epoll: EPOLLERR | EPOLLHUP).
            bits |= IoEvents::kHangup;
        }
    }
    if (eof && event.fflags != 0) {
        bits |= IoEvents::kError; // fflags holds the socket's pending error
    }
    if ((event.flags & EV_ERROR) != 0) {
        bits |= IoEvents::kError;
    }
    return bits;
}

class KqueuePoller final : public Poller {
public:
    explicit KqueuePoller(int kq) noexcept : kq_(kq) {}
    KqueuePoller(const KqueuePoller&) = delete;
    KqueuePoller& operator=(const KqueuePoller&) = delete;
    KqueuePoller(KqueuePoller&&) = delete;
    KqueuePoller& operator=(KqueuePoller&&) = delete;
    ~KqueuePoller() override { ::close(kq_); }

    Status add(SocketHandle socket, std::uint64_t token, Interest interest) override {
        return apply(socket, token, interest, "kevent(add)");
    }

    Status modify(SocketHandle socket, std::uint64_t token, Interest interest) override {
        return apply(socket, token, interest, "kevent(modify)");
    }

    void remove(SocketHandle socket, std::uint64_t token) noexcept override {
        static_cast<void>(apply(socket, token, Interest::none, "kevent(remove)"));
    }

    Result<std::size_t> wait(std::span<PollEvent> out, std::chrono::nanoseconds timeout) override {
        if (raw_.size() < out.size()) {
            raw_.resize(out.size());
        }
        timespec limit{};
        const timespec* limit_ptr = nullptr;
        if (timeout != kWaitForever) {
            const auto clamped = std::max(timeout, std::chrono::nanoseconds::zero());
            const auto seconds = std::chrono::duration_cast<std::chrono::seconds>(clamped);
            limit.tv_sec = static_cast<time_t>(seconds.count());
            limit.tv_nsec = static_cast<long>((clamped - seconds).count());
            limit_ptr = &limit;
        }
        const int count =
            ::kevent(kq_, nullptr, 0, raw_.data(), static_cast<int>(out.size()), limit_ptr);
        if (count < 0) {
            if (errno == EINTR) {
                return std::size_t{0};
            }
            return Error::from_errno(errno).with_context("kevent(wait)");
        }
        std::size_t produced = 0;
        for (int i = 0; i < count; ++i) {
            const struct kevent& event = raw_[static_cast<std::size_t>(i)];
            if (event.filter == EVFILT_USER) {
                continue; // a wake-up; EV_CLEAR has reset it
            }
            out[produced++] =
                PollEvent{.token = from_udata(event.udata), .events = from_kevent(event)};
        }
        return produced;
    }

    void wake() noexcept override {
        struct kevent event{};
        EV_SET(&event, kWakeIdent, EVFILT_USER, 0, NOTE_TRIGGER, 0, nullptr);
        static_cast<void>(::kevent(kq_, &event, 1, nullptr, 0, nullptr));
    }

    std::string_view name() const noexcept override { return "kqueue"; }

private:
    // Adds the wanted filters and deletes the others in one call. EV_RECEIPT reports every
    // change separately, so deleting a filter that was never added (ENOENT) does not stop the
    // rest, and is ignored.
    Status apply(SocketHandle socket, std::uint64_t token, Interest interest,
                 std::string_view what) const noexcept {
        const int fd = to_fd(socket);
        std::array<struct kevent, 2> changes{
            change(fd, EVFILT_READ, has(interest, Interest::read) ? EV_ADD : EV_DELETE, token),
            change(fd, EVFILT_WRITE, has(interest, Interest::write) ? EV_ADD : EV_DELETE, token),
        };
        std::array<struct kevent, 2> receipts{};
        const int count = ::kevent(kq_, changes.data(), static_cast<int>(changes.size()),
                                   receipts.data(), static_cast<int>(receipts.size()), nullptr);
        if (count < 0) {
            return Error::from_errno(errno).with_context(what);
        }
        for (int i = 0; i < count; ++i) {
            const struct kevent& receipt = receipts[static_cast<std::size_t>(i)];
            const auto error = static_cast<int>(receipt.data);
            if ((receipt.flags & EV_ERROR) != 0 && error != 0 && error != ENOENT) {
                return Error::from_errno(error).with_context(what);
            }
        }
        return {};
    }

    int kq_;
    std::vector<struct kevent> raw_;
};

} // namespace

Result<std::unique_ptr<Poller>> create_native_poller() {
    const int kq = ::kqueue();
    if (kq < 0) {
        return Error::from_errno(errno).with_context("kqueue");
    }
    ScopeExit close_kq([&] { ::close(kq); });
    if (::fcntl(kq, F_SETFD, FD_CLOEXEC) != 0) { // NOLINT(cppcoreguidelines-pro-type-vararg)
        return Error::from_errno(errno).with_context("fcntl(kqueue)");
    }
    struct kevent event{};
    EV_SET(&event, kWakeIdent, EVFILT_USER, EV_ADD | EV_CLEAR, 0, 0, nullptr);
    if (::kevent(kq, &event, 1, nullptr, 0, nullptr) != 0) {
        return Error::from_errno(errno).with_context("kevent(EVFILT_USER)");
    }
    close_kq.release();
    return std::unique_ptr<Poller>(std::make_unique<KqueuePoller>(kq));
}

} // namespace degitx::async::detail
