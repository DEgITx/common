#include <degitx/core/assert.hpp>
#include <degitx/http/detail/syntax.hpp>
#include <degitx/http/message.hpp>

#include <array>
#include <charconv>
#include <cstddef>

namespace degitx::http {
namespace {

void append_fields(const Headers& headers, std::string& out) {
    for (const Field field : headers) {
        out.append(field.name).append(": ").append(field.value).append("\r\n");
    }
}

} // namespace

std::string_view to_string(Version version) noexcept {
    return version == Version::http_1_0 ? "HTTP/1.0" : "HTTP/1.1";
}

std::string_view reason_phrase(int status) noexcept {
    switch (status) {
    case 100:
        return "Continue";
    case 101:
        return "Switching Protocols";
    case 103:
        return "Early Hints";
    case 200:
        return "OK";
    case 201:
        return "Created";
    case 202:
        return "Accepted";
    case 203:
        return "Non-Authoritative Information";
    case 204:
        return "No Content";
    case 205:
        return "Reset Content";
    case 206:
        return "Partial Content";
    case 300:
        return "Multiple Choices";
    case 301:
        return "Moved Permanently";
    case 302:
        return "Found";
    case 303:
        return "See Other";
    case 304:
        return "Not Modified";
    case 307:
        return "Temporary Redirect";
    case 308:
        return "Permanent Redirect";
    case 400:
        return "Bad Request";
    case 401:
        return "Unauthorized";
    case 402:
        return "Payment Required";
    case 403:
        return "Forbidden";
    case 404:
        return "Not Found";
    case 405:
        return "Method Not Allowed";
    case 406:
        return "Not Acceptable";
    case 407:
        return "Proxy Authentication Required";
    case 408:
        return "Request Timeout";
    case 409:
        return "Conflict";
    case 410:
        return "Gone";
    case 411:
        return "Length Required";
    case 412:
        return "Precondition Failed";
    case 413:
        return "Content Too Large";
    case 414:
        return "URI Too Long";
    case 415:
        return "Unsupported Media Type";
    case 416:
        return "Range Not Satisfiable";
    case 417:
        return "Expectation Failed";
    case 421:
        return "Misdirected Request";
    case 422:
        return "Unprocessable Content";
    case 425:
        return "Too Early";
    case 426:
        return "Upgrade Required";
    case 428:
        return "Precondition Required";
    case 429:
        return "Too Many Requests";
    case 431:
        return "Request Header Fields Too Large";
    case 451:
        return "Unavailable For Legal Reasons";
    case 500:
        return "Internal Server Error";
    case 501:
        return "Not Implemented";
    case 502:
        return "Bad Gateway";
    case 503:
        return "Service Unavailable";
    case 504:
        return "Gateway Timeout";
    case 505:
        return "HTTP Version Not Supported";
    default:
        return {};
    }
}

Status append_head(const Request& request, std::string& out) {
    if (!detail::is_token(request.method)) {
        return Error{Errc::invalid_argument, "http: method is not a token"};
    }
    if (request.target.empty() || !detail::is_target_text(request.target)) {
        return Error{Errc::invalid_argument, "http: invalid request target"};
    }
    out.append(request.method).append(" ").append(request.target).append(" ");
    out.append(to_string(request.version)).append("\r\n");
    append_fields(request.headers, out);
    out.append("\r\n");
    return {};
}

Status append_head(const Response& response, std::string& out) {
    if (response.status < 100 || response.status > 599) {
        return Error{Errc::invalid_argument, "http: status code outside 100..599"};
    }
    if (!detail::is_field_text(response.reason)) {
        return Error{Errc::invalid_argument, "http: invalid reason phrase"};
    }
    const std::string_view reason =
        response.reason.empty() ? reason_phrase(response.status) : response.reason;
    const std::array<char, 3> code{static_cast<char>('0' + (response.status / 100)),
                                   static_cast<char>('0' + (response.status / 10 % 10)),
                                   static_cast<char>('0' + (response.status % 10))};
    out.append(to_string(response.version)).append(" ").append(code.data(), code.size());
    out.append(" ").append(reason).append("\r\n");
    append_fields(response.headers, out);
    out.append("\r\n");
    return {};
}

void append_chunk_header(std::uint64_t size, std::string& out) {
    DEGITX_ASSERT_MSG(size > 0, "a chunk of size 0 ends the body: use append_last_chunk()");
    std::array<char, 16> digits{};
    const auto [end, error] = std::to_chars(digits.data(), digits.data() + digits.size(), size, 16);
    DEGITX_ASSERT(error == std::errc{});
    out.append(digits.data(), end).append("\r\n");
}

void append_chunk(std::string_view data, std::string& out) {
    if (data.empty()) {
        return;
    }
    append_chunk_header(data.size(), out);
    out.append(data).append("\r\n");
}

void append_last_chunk(const Headers& trailers, std::string& out) {
    out.append("0\r\n");
    append_fields(trailers, out);
    out.append("\r\n");
}

} // namespace degitx::http
