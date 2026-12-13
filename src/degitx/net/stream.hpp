#pragma once

// Stream: what protocol code needs from a byte stream, so the same code runs over TCP and TLS.
//
//   template <net::Stream S>
//   async::Task<Status> send_request(S& stream, std::string_view request) {
//       DEGITX_CO_TRY(co_await stream.write_all(std::as_bytes(std::span(request))));
//       ...
//   }
//
// read_some(buffer) reads at least one byte, waiting for it; 0 is the end of the stream (or an
// empty buffer). write_all(data) writes everything. Both report failures as Error and are
// cancellable. net::TcpSocket and tls::Stream model it.

#include <degitx/async/task.hpp>
#include <degitx/core/result.hpp>
#include <degitx/net/io.hpp>

#include <concepts>
#include <cstddef>

namespace degitx::net {

template <class S>
concept Stream = requires(S& stream, MutableBuffer in, ConstBuffer out) {
    { stream.read_some(in) } -> std::same_as<async::Task<Result<std::size_t>>>;
    { stream.write_all(out) } -> std::same_as<async::Task<Status>>;
};

} // namespace degitx::net
