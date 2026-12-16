#pragma once

// HTTP/1.1 messages (RFC 9112): requests and responses, and writing them.
//
//   http::Request request{.method = "GET", .target = "/feed.xml"};
//   DEGITX_TRY(request.headers.add("Host", "example.com"));
//   std::string out;
//   DEGITX_TRY(http::append_head(request, out));    // "GET /feed.xml HTTP/1.1\r\nHost: ..."
//
//   http::append_chunk(piece, out);                  // a chunked body, piece by piece
//   http::append_last_chunk({}, out);                // ... and its end
//
// Messages are plain values. append_head() checks the parts it writes, so nothing taken from
// elsewhere can inject a line: the method must be a token, the target visible ASCII
// (RFC 3986 characters, '%' escapes complete), the reason phrase free of controls and the status
// in 100..599 (Errc::invalid_argument otherwise). Headers are checked when they are added.
// Framing fields (Content-Length, Transfer-Encoding) are the caller's: append_head() writes the
// headers as they are.

#include <degitx/core/export.hpp>
#include <degitx/core/result.hpp>
#include <degitx/http/headers.hpp>

#include <cstdint>
#include <string>
#include <string_view>

namespace degitx::http {

enum class Version : std::uint8_t {
    http_1_0,
    http_1_1,
};

// "HTTP/1.0" or "HTTP/1.1".
[[nodiscard]] DEGITX_API std::string_view to_string(Version version) noexcept;

struct Request {
    std::string method = "GET";
    // As on the request line: "/path?query" (origin-form), an absolute URL (absolute-form, to
    // proxies), "host:port" (authority-form, CONNECT) or "*" (asterisk-form, OPTIONS).
    std::string target = "/";
    Version version = Version::http_1_1;
    Headers headers = {}; // NOLINT(readability-redundant-member-init)
};

struct Response {
    int status = 200;
    // Empty: append_head() writes reason_phrase(status).
    std::string reason = {}; // NOLINT(readability-redundant-member-init)
    Version version = Version::http_1_1;
    Headers headers = {}; // NOLINT(readability-redundant-member-init)
};

// The phrase RFC 9110 gives a status ("Not Found" for 404); empty for codes it does not define.
[[nodiscard]] DEGITX_API std::string_view reason_phrase(int status) noexcept;

// Appends the request line or status line, the header fields and the empty line ending the
// head. Errc::invalid_argument for a part that cannot be written (see the file comment); `out`
// is unchanged then.
[[nodiscard]] DEGITX_API Status append_head(const Request& request, std::string& out);
[[nodiscard]] DEGITX_API Status append_head(const Response& response, std::string& out);

// The chunked transfer coding (RFC 9112 §7.1). append_chunk_header() writes the size line of a
// chunk of `size` bytes (> 0; the data and its CRLF follow from the caller), append_chunk() a
// whole chunk (nothing for empty data, which would end the body), append_last_chunk() the end of
// the body with optional trailer fields.
DEGITX_API void append_chunk_header(std::uint64_t size, std::string& out);
DEGITX_API void append_chunk(std::string_view data, std::string& out);
DEGITX_API void append_last_chunk(const Headers& trailers, std::string& out);

} // namespace degitx::http
