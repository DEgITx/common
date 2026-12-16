#pragma once

// Percent-encoding (RFC 3986 §2.1) and application/x-www-form-urlencoded text.
//
//   std::string path = "/search/" + url::percent_encode("a b/c", url::EncodeSet::path_segment);
//   // "/search/a%20b%2Fc"
//   DEGITX_TRY_ASSIGN(std::string text, url::percent_decode("a%20b"));      // "a b"
//   DEGITX_TRY_ASSIGN(std::string value, url::form_decode("a+b%26c"));      // "a b&c"
//
// Encoding works on bytes: text is expected to be UTF-8, and every byte outside the set is
// written as %XX with upper-case hex digits. Decoding is strict: a '%' must be followed by two
// hex digits, anything else is Errc::parse_error. Decoded bytes are returned as they are (they
// are not checked to be UTF-8).
//
// Thread-safety: pure functions.

#include <degitx/core/export.hpp>
#include <degitx/core/result.hpp>

#include <cstdint>
#include <string>
#include <string_view>

namespace degitx::url {

// Which bytes stay as they are; every other byte is percent-encoded.
enum class EncodeSet : std::uint8_t {
    unreserved,   // ALPHA DIGIT - . _ ~ only: the strictest set (also for signatures, e.g. OAuth)
    path_segment, // one path segment: pchar, so '/' is encoded
    path,         // a whole path: pchar and '/'
    query,        // a whole query or fragment: pchar, '/' and '?'
    userinfo,     // a user name or password: unreserved and sub-delims (':' is encoded)
    form,         // one name or value of a form or query parameter (WHATWG urlencoded):
                  // ALPHA DIGIT * - . _ stay, a space becomes '+'
};

DEGITX_API void percent_encode_to(std::string& out, std::string_view text, EncodeSet set);
[[nodiscard]] DEGITX_API std::string percent_encode(std::string_view text, EncodeSet set);

// Decodes %XX escapes. On error `out` is unchanged.
[[nodiscard]] DEGITX_API Status percent_decode_to(std::string& out, std::string_view text);
[[nodiscard]] DEGITX_API Result<std::string> percent_decode(std::string_view text);

// percent_decode that also turns '+' into a space: names and values of form and query
// parameters.
[[nodiscard]] DEGITX_API Status form_decode_to(std::string& out, std::string_view text);
[[nodiscard]] DEGITX_API Result<std::string> form_decode(std::string_view text);

// Repairs a URL found in the wild (feeds, HTML attributes, user input) so that it follows the
// RFC 3986 character rules, the way browsers do before parsing:
//   - leading and trailing spaces and control characters are removed, and so are tabs and
//     line breaks anywhere;
//   - bytes no URL may contain (other controls, space, non-ASCII, " < > \ ^ ` { | }) are
//     percent-encoded, so are '[' and ']' outside the host, and every '#' after the first;
//   - a '%' that does not start an escape becomes "%25".
// Valid URLs come back unchanged. The result can still fail to parse where its structure is
// wrong (a bad port, an unclosed IP literal, an empty scheme).
[[nodiscard]] DEGITX_API std::string sanitize(std::string_view text);

} // namespace degitx::url
