#pragma once

// Url: a URI reference (RFC 3986) parsed into its components.
//
//   DEGITX_TRY_ASSIGN(url::Url page, url::Url::parse("https://example.com/news/index.html"));
//   page.host();                 // "example.com"
//   page.port_or_default();      // 443
//   DEGITX_TRY_ASSIGN(url::Url link, page.resolve("../img/a.png?x=1"));
//   link.text();                 // "https://example.com/img/a.png?x=1"
//   url::Url::parse("HTTP://Example.COM:80/a/./b/../c").value().normalized().text();
//                                // "http://example.com/a/c"
//
// Grammar: RFC 3986, strictly. Every character must be allowed where it stands and every '%'
// must start an escape; text from the wild (spaces, non-ASCII, '|') can be repaired first with
// url::sanitize() (percent.hpp). Components are returned as written, still percent-encoded;
// decode them with percent_decode() where the scheme says they are text. Host names are not
// converted to IDNA, and an IPv6 zone ("%25eth0", RFC 6874) is not accepted.
//
// Schemes known to need a host (http, https, ws, wss) must have a non-empty authority host;
// they and ftp also have default ports, and an empty path means "/" for them in normalized().
//
// A Url owns its text; the accessors return views into it, valid while the Url is alive and
// unchanged. Thread-safety: a value type.

#include <degitx/core/export.hpp>
#include <degitx/core/hash.hpp>
#include <degitx/core/result.hpp>
// The component has no separate umbrella header: url.hpp brings in all of it.
#include <degitx/url/percent.hpp>
#include <degitx/url/query.hpp>

#include <compare>
#include <cstddef>
#include <cstdint>
#include <format>
#include <functional>
#include <optional>
#include <string>
#include <string_view>

namespace degitx::url {

enum class HostKind : std::uint8_t {
    none,      // no authority
    name,      // a registered name (possibly empty, as in "file:///etc")
    ipv4,      // a dotted quad, e.g. "10.0.0.1"
    ipv6,      // an IP literal with an IPv6 address, e.g. "[::1]"
    ip_future, // an IP literal of a future version, e.g. "[v7.x]"
};

// The port a scheme uses when the URL names none: 80 for http and ws, 443 for https and wss,
// 21 for ftp. The scheme is compared ignoring case.
[[nodiscard]] DEGITX_API std::optional<std::uint16_t>
default_port(std::string_view scheme) noexcept;

class Url {
public:
    // An empty relative reference ("": the current document).
    Url() = default;

    // An absolute URL: it must have a scheme. Errc::parse_error with the offending offset
    // otherwise, Errc::limit_exceeded for text of 4 GiB or more.
    [[nodiscard]] DEGITX_API static Result<Url> parse(std::string_view text);
    // Any URI reference: an absolute URL or a relative one ("../a", "//host/x", "?q", "#f").
    [[nodiscard]] DEGITX_API static Result<Url> parse_reference(std::string_view text);

    // The whole URL, as parsed (or as built by resolve() or normalized()).
    [[nodiscard]] std::string_view text() const noexcept { return text_; }
    [[nodiscard]] const std::string& str() const noexcept { return text_; }

    // Without ':'; empty for a relative reference.
    [[nodiscard]] std::string_view scheme() const noexcept { return view(scheme_); }
    [[nodiscard]] bool has_scheme() const noexcept { return has(kHasScheme); }

    // "userinfo@host:port" without the leading "//"; empty if there is none (or it is empty).
    [[nodiscard]] DEGITX_API std::string_view authority() const noexcept;
    [[nodiscard]] bool has_authority() const noexcept { return host_kind_ != HostKind::none; }
    // Without '@'; nullopt if there is none.
    [[nodiscard]] std::optional<std::string_view> userinfo() const noexcept {
        return optional_view(userinfo_, kHasUserinfo);
    }
    // As written, with the brackets of an IP literal: "example.com", "[::1]".
    [[nodiscard]] std::string_view host() const noexcept { return view(host_); }
    // host() without the brackets of an IP literal: what a resolver or a connect takes.
    [[nodiscard]] DEGITX_API std::string_view hostname() const noexcept;
    [[nodiscard]] HostKind host_kind() const noexcept { return host_kind_; }
    // The port in the URL; nullopt when there is none or it is empty ("host:").
    [[nodiscard]] std::optional<std::uint16_t> port() const noexcept {
        if (!has(kHasPortValue)) {
            return std::nullopt;
        }
        return port_value_;
    }
    // port(), else the scheme's default_port().
    [[nodiscard]] DEGITX_API std::optional<std::uint16_t> port_or_default() const noexcept;

    // As written; may be empty.
    [[nodiscard]] std::string_view path() const noexcept { return view(path_); }
    // Without '?'; nullopt if there is none, "" for a bare '?'.
    [[nodiscard]] std::optional<std::string_view> query() const noexcept {
        return optional_view(query_, kHasQuery);
    }
    // Without '#'; nullopt if there is none, "" for a bare '#'.
    [[nodiscard]] std::optional<std::string_view> fragment() const noexcept {
        return optional_view(fragment_, kHasFragment);
    }
    // The path and "?query" if any: the origin-form of an HTTP request target (an empty path
    // stands for "/" there).
    [[nodiscard]] DEGITX_API std::string_view path_and_query() const noexcept;
    // The whole URL up to the '#': what is fetched, or compared when the fragment does not
    // matter.
    [[nodiscard]] DEGITX_API std::string_view without_fragment() const noexcept;

    // Resolves a reference against this URL as its base (RFC 3986 §5.2, the strict variant):
    // "../b" against "http://a/x/y" is "http://a/b". The base must have a scheme, otherwise
    // Errc::invalid_argument; a reference that does not parse is Errc::parse_error.
    [[nodiscard]] DEGITX_API Result<Url> resolve(const Url& reference) const;
    [[nodiscard]] DEGITX_API Result<Url> resolve(std::string_view reference) const;

    // The syntax- and scheme-based normal form (RFC 3986 §6.2.2, §6.2.3): lower-case scheme
    // and host, upper-case hex in escapes, unreserved characters decoded, dot segments removed
    // (URLs with a scheme), the scheme's default port and an empty port dropped, and "/" for an
    // empty path of http, https, ws, wss and ftp. URLs equal after normalization identify the
    // same resource. Query and fragment keep their order and delimiters.
    [[nodiscard]] DEGITX_API Url normalized() const;

    // By text: exact comparison (normalize first to compare resources).
    friend bool operator==(const Url& a, const Url& b) noexcept { return a.text_ == b.text_; }
    friend std::strong_ordering operator<=>(const Url& a, const Url& b) noexcept {
        return a.text_.compare(b.text_) <=> 0;
    }

private:
    struct Range {
        std::uint32_t begin = 0;
        std::uint32_t end = 0;
    };

    static constexpr std::uint8_t kHasScheme = 1U << 0U;
    static constexpr std::uint8_t kHasUserinfo = 1U << 1U;
    static constexpr std::uint8_t kHasPort = 1U << 2U; // a ':' after the host
    static constexpr std::uint8_t kHasPortValue = 1U << 3U;
    static constexpr std::uint8_t kHasQuery = 1U << 4U;
    static constexpr std::uint8_t kHasFragment = 1U << 5U;

    friend struct Parser;

    [[nodiscard]] bool has(std::uint8_t flag) const noexcept { return (flags_ & flag) != 0; }
    [[nodiscard]] std::string_view view(Range range) const noexcept {
        return std::string_view{text_}.substr(range.begin, range.end - range.begin);
    }
    [[nodiscard]] std::optional<std::string_view> optional_view(Range range,
                                                                std::uint8_t flag) const noexcept {
        if (!has(flag)) {
            return std::nullopt;
        }
        return view(range);
    }

    std::string text_;
    Range scheme_;
    Range userinfo_;
    Range host_;
    Range port_;
    Range path_;
    Range query_;
    Range fragment_;
    std::uint16_t port_value_ = 0;
    std::uint8_t flags_ = 0;
    HostKind host_kind_ = HostKind::none;
};

} // namespace degitx::url

template <>
struct degitx::Hash<degitx::url::Url> {
    [[nodiscard]] std::size_t operator()(const degitx::url::Url& url) const noexcept {
        return Hash<std::string_view>{}(url.text());
    }
};

template <>
struct std::hash<degitx::url::Url> : degitx::Hash<degitx::url::Url> {};

template <>
struct std::formatter<degitx::url::Url> : std::formatter<std::string_view> {
    template <class FormatContext>
    auto format(const degitx::url::Url& url, FormatContext& context) const {
        return std::formatter<std::string_view>::format(url.text(), context);
    }
};
