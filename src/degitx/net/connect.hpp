#pragma once

// Connecting to a host with several addresses: Happy Eyeballs (RFC 8305).
//
//   DEGITX_CO_TRY_ASSIGN(
//       net::TcpSocket socket,
//       co_await async::with_timeout(net::connect(pool, "example.com", 443), 10s));
//
// The addresses are tried in the resolver's order with the families interleaved (IPv6, IPv4,
// IPv6, ... when the first is IPv6). An attempt starts when the previous one fails or after
// `attempt_delay`, whichever comes first; earlier attempts keep running. The first connection
// established wins, and the other attempts are cancelled. So a broken IPv6 path costs
// `attempt_delay`, not a connect timeout, and a dead address does not stall the next one.
//
// If every attempt fails, the error of the first one to fail is returned (with context naming the
// host). Cancellation cancels every attempt (Errc::cancelled); with_timeout bounds the whole
// operation. A connection that wins despite a cancellation is kept.

#include <degitx/async/task.hpp>
#include <degitx/async/thread_pool.hpp>
#include <degitx/core/export.hpp>
#include <degitx/core/result.hpp>
#include <degitx/net/endpoint.hpp>
#include <degitx/net/resolve.hpp>
#include <degitx/net/tcp.hpp>

#include <chrono>
#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

namespace degitx::net {

struct ConnectOptions {
    // RFC 8305 "Connection Attempt Delay": it recommends 250 ms, and no less than 100 ms on the
    // open internet. Values below 10 ms are raised to 10 ms.
    std::chrono::milliseconds attempt_delay{250};
    // Only addresses of this family when connecting by name; nullopt: both.
    std::optional<IpFamily> family = std::nullopt;
};

// Connects to the first of `endpoints` to accept (see the file comment). Errc::invalid_argument
// for an empty list.
[[nodiscard]] DEGITX_API async::Task<Result<TcpSocket>> connect(std::vector<Endpoint> endpoints,
                                                                ConnectOptions options = {});

// Resolves `host` on `pool` (a numeric address needs no lookup) and connects to `port` on its
// addresses.
[[nodiscard]] DEGITX_API async::Task<Result<TcpSocket>> connect(async::ThreadPool& pool,
                                                                std::string_view host,
                                                                std::uint16_t port,
                                                                ConnectOptions options = {});

namespace detail {

// The attempt order of RFC 8305 §4: families alternate, starting with the first address's, and
// keep the resolver's order within each family.
[[nodiscard]] DEGITX_API std::vector<Endpoint>
interleave_families(const std::vector<Endpoint>& endpoints);

} // namespace detail

} // namespace degitx::net
