// Url, percent-encoding, sanitize() and query parameters on untrusted text:
//   - whatever parses re-parses to the same components; normalization gives a URL that parses
//     and is a fixed point; resolution against a base gives a URL with a scheme;
//   - sanitize() is idempotent and leaves valid URLs alone;
//   - decoding inverts encoding for every set; strict decoding fails exactly on a bad '%'.

#include <degitx/core/ascii.hpp>
#include <degitx/core/assert.hpp>
#include <degitx/url/url.hpp>

#include <fuzz_target.hpp>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace {

using degitx::Result;
using degitx::url::EncodeSet;
using degitx::url::Url;

void check_url(const Url& url) {
    const Result<Url> again = Url::parse_reference(url.text());
    DEGITX_CHECK(again.has_value());
    DEGITX_CHECK(again->scheme() == url.scheme() && again->authority() == url.authority() &&
                 again->host() == url.host() && again->port() == url.port() &&
                 again->path() == url.path() && again->query() == url.query() &&
                 again->fragment() == url.fragment());
    DEGITX_CHECK(url.authority().find(url.host()) != std::string_view::npos);
    DEGITX_CHECK(url.host().find(url.hostname()) != std::string_view::npos);
    DEGITX_CHECK(url.text().starts_with(url.without_fragment()));

    const Url normal = url.normalized();
    DEGITX_CHECK_MSG(normal.normalized() == normal, "'{}' normalizes to '{}', then to '{}'",
                     url.text(), normal.text(), normal.normalized().text());
    DEGITX_CHECK(normal.has_scheme() == url.has_scheme());
    // Decoding may turn a name into an address ("%31.2.3.4"), but never adds or drops a host.
    DEGITX_CHECK(normal.has_authority() == url.has_authority());
    DEGITX_CHECK(normal.port_or_default() == url.port_or_default());

    static const Url kBase = Url::parse("http://a/b/c/d;p?q").value();
    const Result<Url> resolved = kBase.resolve(url);
    if (resolved) {
        DEGITX_CHECK(resolved->has_scheme());
        DEGITX_CHECK(resolved->fragment() == url.fragment());
        DEGITX_CHECK(resolved->normalized().normalized() == resolved->normalized());
    } else {
        DEGITX_CHECK(resolved.error().code() == degitx::Errc::parse_error);
    }
    if (url.has_scheme()) {
        const Result<Url> self = url.resolve(Url{});
        DEGITX_CHECK(self.has_value() && self->without_fragment() == url.without_fragment());
    }
}

void check_percent(std::string_view text) {
    for (const EncodeSet set : {EncodeSet::unreserved, EncodeSet::path_segment, EncodeSet::path,
                                EncodeSet::query, EncodeSet::userinfo}) {
        const std::string encoded = degitx::url::percent_encode(text, set);
        DEGITX_CHECK(degitx::url::percent_decode(encoded).value() == text);
    }
    const std::string form = degitx::url::percent_encode(text, EncodeSet::form);
    DEGITX_CHECK(degitx::url::form_decode(form).value() == text);

    bool well_formed = true;
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '%') {
            if (i + 2 >= text.size() || !degitx::ascii_is_hex_digit(text[i + 1]) ||
                !degitx::ascii_is_hex_digit(text[i + 2])) {
                well_formed = false;
                break;
            }
            i += 2;
        }
    }
    DEGITX_CHECK(degitx::url::percent_decode(text).has_value() == well_formed);
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    const std::string_view text(reinterpret_cast<const char*>(data), size);

    const Result<Url> url = Url::parse_reference(text);
    if (url) {
        check_url(*url);
        DEGITX_CHECK(degitx::url::sanitize(text) == text);
    }
    const std::string repaired = degitx::url::sanitize(text);
    DEGITX_CHECK(degitx::url::sanitize(repaired) == repaired);
    if (const Result<Url> fixed = Url::parse_reference(repaired)) {
        check_url(*fixed);
    }

    check_percent(text);
    for (const degitx::url::QueryParam& param : degitx::url::query_params(text)) {
        DEGITX_CHECK(!param.name.empty() || !param.value.empty() ||
                     text.find('=') != std::string_view::npos);
    }
    return 0;
}
