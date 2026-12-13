#include <degitx/core/ascii.hpp>
#include <degitx/net/detail/parse.hpp>
#include <degitx/net/endpoint.hpp>

#include <array>
#include <charconv>
#include <optional>

namespace degitx::net {
namespace detail {

std::optional<std::uint16_t> parse_port(std::string_view text) noexcept {
    if (text.empty() || text.size() > 5 || (text.size() > 1 && text[0] == '0')) {
        return std::nullopt;
    }
    unsigned value = 0;
    for (const char c : text) {
        if (!ascii_is_digit(c)) {
            return std::nullopt;
        }
        value = (value * 10) + static_cast<unsigned>(c - '0');
    }
    if (value > 65535) {
        return std::nullopt;
    }
    return static_cast<std::uint16_t>(value);
}

} // namespace detail

namespace {

// The host and port text of "host:port" or "[host]:port"; `bracketed` tells which form it was.
struct SplitText {
    std::string_view host;
    std::string_view port;
    bool bracketed = false;
};

[[nodiscard]] std::optional<SplitText> split(std::string_view text) noexcept {
    if (text.starts_with('[')) {
        const std::size_t close = text.find(']');
        if (close == std::string_view::npos || close + 1 >= text.size() || text[close + 1] != ':') {
            return std::nullopt;
        }
        return SplitText{
            .host = text.substr(1, close - 1), .port = text.substr(close + 2), .bracketed = true};
    }
    const std::size_t colon = text.rfind(':');
    if (colon == std::string_view::npos) {
        return std::nullopt;
    }
    const std::string_view host = text.substr(0, colon);
    if (host.find(':') != std::string_view::npos) {
        return std::nullopt; // an unbracketed IPv6 address: the port would be ambiguous
    }
    return SplitText{.host = host, .port = text.substr(colon + 1), .bracketed = false};
}

} // namespace

Result<Endpoint> Endpoint::parse(std::string_view text) {
    const auto parts = split(text);
    if (parts) {
        const auto address = detail::parse_ip(parts->host);
        const auto port = detail::parse_port(parts->port);
        // Brackets exactly for IPv6, so that parse(to_string(e)) == e and nothing else parses.
        if (address && port && address->is_v6() == parts->bracketed) {
            return Endpoint{.address = *address, .port = *port};
        }
    }
    return Error(Errc::parse_error, R"(not an IP endpoint ("a.b.c.d:port" or "[v6]:port"))");
}

void Endpoint::append_to(std::string& out) const {
    if (address.is_v6()) {
        out.push_back('[');
        address.append_to(out);
        out.push_back(']');
    } else {
        address.append_to(out);
    }
    std::array<char, 8> buffer{};
    buffer[0] = ':';
    auto* const end = std::to_chars(buffer.data() + 1, buffer.data() + buffer.size(), port).ptr;
    out.append(buffer.data(), end);
}

std::string Endpoint::to_string() const {
    std::string text;
    append_to(text);
    return text;
}

Result<HostPort> split_host_port(std::string_view text) {
    const auto parts = split(text);
    if (parts && !parts->host.empty()) {
        if (const auto port = detail::parse_port(parts->port)) {
            return HostPort{.host = parts->host, .port = *port};
        }
    }
    return Error(Errc::parse_error, R"(not "host:port" or "[v6]:port")");
}

} // namespace degitx::net
