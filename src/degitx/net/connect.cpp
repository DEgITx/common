#include <degitx/async/stop.hpp>
#include <degitx/async/sync.hpp>
#include <degitx/async/task_scope.hpp>
#include <degitx/async/timeout.hpp>
#include <degitx/net/connect.hpp>

#include <algorithm>
#include <format>
#include <optional>
#include <string>
#include <utility>

namespace degitx::net {
namespace detail {

std::vector<Address> interleave_families(const std::vector<Address>& addresses) {
    std::vector<Address> first;
    std::vector<Address> second;
    for (const Address& address : addresses) {
        (address.ip.family() == addresses.front().ip.family() ? first : second).push_back(address);
    }
    std::vector<Address> order;
    order.reserve(addresses.size());
    for (std::size_t i = 0; i < std::max(first.size(), second.size()); ++i) {
        if (i < first.size()) {
            order.push_back(first[i]);
        }
        if (i < second.size()) {
            order.push_back(second[i]);
        }
    }
    return order;
}

} // namespace detail

namespace {

// The state of one connect(), shared with its attempts (all on the caller's loop).
struct Race {
    std::optional<TcpSocket> winner;
    std::optional<Error> first_error;
    std::size_t running = 0;
    // Set whenever an attempt finishes.
    async::Event changed;
};

async::Task<void> attempt(Address address, Race* race) {
    Result<TcpSocket> socket = co_await TcpSocket::connect(address);
    --race->running;
    if (socket) {
        if (!race->winner) {
            race->winner.emplace(std::move(*socket));
        } // else a later winner: closed here
    } else if (!race->first_error && socket.error() != Errc::cancelled) {
        race->first_error = std::move(socket).error();
    }
    race->changed.set();
}

async::Task<Status> wait_for_change(async::Event* changed) {
    co_return co_await changed->wait();
}

} // namespace

async::Task<Result<TcpSocket>> connect(std::vector<Address> addresses, ConnectOptions options) {
    if (addresses.empty()) {
        co_return Error(Errc::invalid_argument, "connecting to an empty list of addresses");
    }
    if (addresses.size() == 1) {
        co_return co_await TcpSocket::connect(addresses.front());
    }
    const std::vector<Address> order = detail::interleave_families(addresses);
    const auto attempt_delay =
        std::max<std::chrono::milliseconds>(options.attempt_delay, std::chrono::milliseconds(10));

    async::EventLoop& loop = co_await async::current_loop();
    const async::StopToken stop = co_await async::current_stop_token();
    Race race; // outlives the scope: attempts refer to it
    bool cancelled = false;
    {
        async::TaskScope attempts(loop, stop);
        std::size_t next = 0;
        while (true) {
            if (!race.winner && next < order.size()) {
                ++race.running;
                attempts.spawn(attempt(order[next++], &race));
            }
            const bool more = next < order.size();
            if (race.winner || (!more && race.running == 0)) {
                break;
            }
            // Wait for an attempt to finish or, while addresses remain, for the attempt delay.
            Status waited =
                more ? co_await async::with_timeout(wait_for_change(&race.changed), attempt_delay)
                     : co_await race.changed.wait();
            if (!waited && waited.error() == Errc::cancelled) {
                cancelled = true;
                break;
            }
            race.changed.reset();
        }
        attempts.request_stop();
        co_await attempts.join();
    }
    if (race.winner) {
        co_return std::move(*race.winner);
    }
    if (cancelled || !race.first_error) {
        co_return Errc::cancelled;
    }
    co_return std::move(*race.first_error);
}

// NOLINTNEXTLINE(cppcoreguidelines-avoid-reference-coroutine-parameters): outlives the task
async::Task<Result<TcpSocket>> connect(async::ThreadPool& pool, std::string_view host_text,
                                       std::uint16_t port, ConnectOptions options) {
    const std::string host(host_text); // copied before the first suspension
    Result<std::vector<IpAddress>> ips = co_await resolve(pool, host, {.family = options.family});
    if (!ips) {
        co_return std::move(ips).error();
    }
    std::vector<Address> addresses;
    addresses.reserve(ips->size());
    for (const IpAddress& ip : *ips) {
        addresses.push_back(Address{.ip = ip, .port = port});
    }
    Result<TcpSocket> socket = co_await connect(std::move(addresses), options);
    if (!socket && socket.error() != Errc::cancelled) {
        co_return std::move(socket).error().with_context(
            std::format("connecting to {}:{}", host, port));
    }
    co_return socket;
}

} // namespace degitx::net
