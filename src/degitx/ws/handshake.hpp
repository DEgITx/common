#pragma once

// The WebSocket opening handshake (RFC 6455 §4): an HTTP/1.1 GET with "Upgrade: websocket"
// answered by 101 Switching Protocols. These functions check and write its fields; the HTTP
// exchange itself is http::Server / http::Client's (Exchange::upgrade, ResponseStream::upgrade).
//
//   Server:                                           Client:
//   DEGITX_TRY_ASSIGN(auto key,                       const std::string key = ws::make_key();
//       ws::check_request(exchange.request()));       DEGITX_TRY(ws::add_request_fields(
//   DEGITX_TRY_ASSIGN(http::Response response,            request.headers, key));
//       ws::accept_response(key));                    ...open, then:
//   ... exchange.upgrade(std::move(response))         DEGITX_TRY(ws::check_response(
//                                                         stream.response(), key));
//
// Subprotocols (Sec-WebSocket-Protocol) are offered by the client and at most one is chosen
// by the server. No extension is negotiated: a server ignores the ones offered, and a client
// refuses a response that names one (frames with RSV bits are then a protocol error).
//
// Thread-safety: pure functions (make_key reads the OS random source, which is thread-safe).

#include <degitx/core/export.hpp>
#include <degitx/core/result.hpp>
#include <degitx/http/message.hpp>

#include <span>
#include <string>
#include <string_view>

namespace degitx::ws {

// The protocol version this library speaks.
inline constexpr std::string_view kVersion = "13";

// Sec-WebSocket-Accept for a Sec-WebSocket-Key: base64(SHA-1(key + RFC 6455's GUID)).
[[nodiscard]] DEGITX_API std::string accept_key(std::string_view key);
// A new Sec-WebSocket-Key: 16 bytes from the OS random source, base64.
[[nodiscard]] DEGITX_API std::string make_key();

// --- Server --------------------------------------------------------------------------------------

// Checks a request to open a WebSocket (RFC 6455 §4.2.1) and returns its Sec-WebSocket-Key (a
// view into the request). Errc::invalid_argument for a request that is not a valid WebSocket
// request (answer 400); Errc::unsupported for another protocol version (answer 426 with
// "Sec-WebSocket-Version: 13").
[[nodiscard]] DEGITX_API Result<std::string_view> check_request(const http::Request& request);

// Whether the client offered `protocol` among its subprotocols.
[[nodiscard]] DEGITX_API bool offers_protocol(const http::Request& request,
                                              std::string_view protocol);

// The 101 response that accepts a request with `key`, choosing `protocol` (empty: none).
[[nodiscard]] DEGITX_API Result<http::Response> accept_response(std::string_view key,
                                                                std::string_view protocol = {});

// --- Client --------------------------------------------------------------------------------------

// Adds Upgrade, Connection, Sec-WebSocket-Key and Sec-WebSocket-Version, and
// Sec-WebSocket-Protocol when `protocols` are offered (most preferred first).
[[nodiscard]] DEGITX_API Status add_request_fields(http::Headers& headers, std::string_view key,
                                                   std::span<const std::string> protocols = {});

// Checks the server's answer to a request sent with `key` and `protocols` (RFC 6455 §4.1):
// 101, Upgrade and Connection, the accept value, no extension, and a subprotocol among those
// offered. Returns the subprotocol chosen (empty if none). Errc::protocol_error otherwise; a
// response other than 101 is Errc::permission_denied (the server refused: 401, 403, 404...).
[[nodiscard]] DEGITX_API Result<std::string>
check_response(const http::Response& response, std::string_view key,
               std::span<const std::string> protocols = {});

} // namespace degitx::ws
