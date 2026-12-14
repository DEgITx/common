#include <degitx/core/ascii.hpp>
#include <degitx/core/encoding.hpp>
#include <degitx/crypto/sha1.hpp>
#include <degitx/sys/random.hpp>
#include <degitx/ws/handshake.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <format>
#include <vector>

namespace degitx::ws {
namespace {

constexpr std::string_view kGuid = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
constexpr std::size_t kKeyBytes = 16;

// A token (RFC 9110 §5.6.2), as subprotocol names must be.
bool is_token(std::string_view text) noexcept {
    constexpr std::string_view kSymbols = "!#$%&'*+-.^_`|~";
    return !text.empty() && std::ranges::all_of(text, [&](char c) {
        return ascii_is_alnum(c) || kSymbols.find(c) != std::string_view::npos;
    });
}

// A field that must appear once; its value, or nullopt.
std::optional<std::string_view> single(const http::Headers& headers, std::string_view name) {
    return headers.count(name) == 1 ? headers.get(name) : std::nullopt;
}

} // namespace

std::string accept_key(std::string_view key) {
    crypto::Sha1 sha;
    sha.update(key);
    sha.update(kGuid);
    const auto digest = sha.finish();
    return base64_encode(std::span<const std::byte>(digest));
}

std::string make_key() {
    std::array<std::byte, kKeyBytes> bytes{};
    sys::secure_random(bytes);
    return base64_encode(bytes);
}

Result<std::string_view> check_request(const http::Request& request) {
    const http::Headers& headers = request.headers;
    if (request.method != "GET" || request.version != http::Version::http_1_1 ||
        !headers.contains("Host")) {
        return Error{Errc::invalid_argument, "ws: an opening handshake is an HTTP/1.1 GET"};
    }
    if (!headers.has_token("Upgrade", "websocket") || !headers.has_token("Connection", "Upgrade")) {
        return Error{Errc::invalid_argument, "ws: the request does not ask for a WebSocket"};
    }
    const std::optional<std::string_view> version = single(headers, "Sec-WebSocket-Version");
    if (!version) {
        return Error{Errc::invalid_argument, "ws: the request has no Sec-WebSocket-Version"};
    }
    if (*version != kVersion) {
        return Error{Errc::unsupported, "ws: the request asks for another protocol version"};
    }
    const std::optional<std::string_view> key = single(headers, "Sec-WebSocket-Key");
    if (!key) {
        return Error{Errc::invalid_argument, "ws: the request has no single Sec-WebSocket-Key"};
    }
    const Result<std::vector<std::byte>> decoded = base64_decode(*key);
    if (!decoded || decoded->size() != kKeyBytes) {
        return Error{Errc::invalid_argument, "ws: the Sec-WebSocket-Key is not 16 bytes in base64"};
    }
    return *key;
}

bool offers_protocol(const http::Request& request, std::string_view protocol) {
    return request.headers.has_token("Sec-WebSocket-Protocol", protocol);
}

Result<http::Response> accept_response(std::string_view key, std::string_view protocol) {
    if (!protocol.empty() && !is_token(protocol)) {
        return Error{Errc::invalid_argument, "ws: a subprotocol name is not a token"};
    }
    http::Response response{.status = 101};
    DEGITX_TRY(response.headers.add("Upgrade", "websocket"));
    DEGITX_TRY(response.headers.add("Connection", "Upgrade"));
    DEGITX_TRY(response.headers.add("Sec-WebSocket-Accept", accept_key(key)));
    if (!protocol.empty()) {
        DEGITX_TRY(response.headers.add("Sec-WebSocket-Protocol", protocol));
    }
    return response;
}

Status add_request_fields(http::Headers& headers, std::string_view key,
                          std::span<const std::string> protocols) {
    std::string offered;
    for (const std::string& protocol : protocols) {
        if (!is_token(protocol)) {
            return Error{Errc::invalid_argument, "ws: a subprotocol name is not a token"};
        }
        offered += offered.empty() ? "" : ", ";
        offered += protocol;
    }
    DEGITX_TRY(headers.set("Upgrade", "websocket"));
    DEGITX_TRY(headers.set("Connection", "Upgrade"));
    DEGITX_TRY(headers.set("Sec-WebSocket-Key", key));
    DEGITX_TRY(headers.set("Sec-WebSocket-Version", kVersion));
    if (!offered.empty()) {
        DEGITX_TRY(headers.set("Sec-WebSocket-Protocol", offered));
    }
    return {};
}

Result<std::string> check_response(const http::Response& response, std::string_view key,
                                   std::span<const std::string> protocols) {
    if (response.status != 101) {
        return Error{Errc::permission_denied,
                     std::format("ws: the server answered {} instead of 101", response.status)};
    }
    const http::Headers& headers = response.headers;
    if (!headers.has_token("Upgrade", "websocket") || !headers.has_token("Connection", "Upgrade")) {
        return Error{Errc::protocol_error, "ws: the response does not switch to WebSocket"};
    }
    if (single(headers, "Sec-WebSocket-Accept") != accept_key(key)) {
        return Error{Errc::protocol_error, "ws: the response has a wrong Sec-WebSocket-Accept"};
    }
    if (headers.contains("Sec-WebSocket-Extensions")) {
        return Error{Errc::protocol_error, "ws: the server chose an extension none was offered"};
    }
    if (!headers.contains("Sec-WebSocket-Protocol")) {
        return std::string{};
    }
    const std::optional<std::string_view> chosen = single(headers, "Sec-WebSocket-Protocol");
    if (!chosen || std::ranges::find(protocols, *chosen) == protocols.end()) {
        return Error{Errc::protocol_error, "ws: the server chose a subprotocol not offered"};
    }
    return std::string(*chosen);
}

} // namespace degitx::ws
