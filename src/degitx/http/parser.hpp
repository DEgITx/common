#pragma once

// Incremental HTTP/1.1 parsers (RFC 9112) for requests and responses.
//
//   http::RequestParser parser;
//   for (;;) {                                        // per chunk of input received
//       DEGITX_TRY_ASSIGN(http::ParseResult step, parser.parse(input));
//       switch (step.status) {
//       case http::ParseStatus::need_more: break;    // everything consumed: receive more
//       case http::ParseStatus::head:      use(parser.request()); break;
//       case http::ParseStatus::body:      append(step.body); break;
//       case http::ParseStatus::complete:  respond(); break;
//       }
//       input.remove_prefix(step.consumed);
//       if (step.status == http::ParseStatus::need_more) break;
//   }
//
// parse() takes any piece of the input and reports one event: the head is complete (head), a
// piece of the body (body: a view into the input, valid as long as the input is), the message is
// complete (complete; the next byte starts the next message), or that it consumed everything
// (need_more). A message is always head, body pieces (none if it has no body), complete.
// The head is copied once, into the Request or Response; the body is not copied. How the input is
// split never changes the result.
//
// Strict (RFC 9112), because lenient parsers on two sides of a connection disagreeing about where
// a message ends is how requests are smuggled:
//   - lines end in CRLF; a bare LF or CR is an error, as is obs-fold (a header line continued on
//     the next) in a request; a response's obs-fold is replaced by spaces, as RFC 9112 asks;
//   - names are tokens with no space before the colon, values have no control characters;
//   - Transfer-Encoding: only "chunked", once and last (other codings: Errc::unsupported); in a
//     request it may not come with Content-Length or in HTTP/1.0; Content-Length is digits,
//     repeated only with the same value; chunk sizes, extensions and the CRLF after each chunk
//     are checked;
//   - a request names a target of the form its method needs, with RFC 3986 characters only, and
//     HTTP/1.1 requests have exactly one Host;
//   - HTTP/1.x only (other versions: Errc::unsupported); HTTP/1.2 and later minors count as 1.1.
// Errors: Errc::parse_error (malformed: answer 400), Errc::limit_exceeded (a ParserLimits value:
// 413, 414 or 431), Errc::unsupported (version or transfer coding: 505 or 501), and from
// finish(), Errc::protocol_error for a message cut short. After an error the parser only returns
// Errc::invalid_state until reset(): the connection should be closed.
//
// Thread-safety: an object is used by one thread at a time.

#include <degitx/core/export.hpp>
#include <degitx/core/result.hpp>
#include <degitx/http/headers.hpp>
#include <degitx/http/message.hpp>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace degitx::http {

struct ParserLimits {
    // The start line, the header fields and the empty line after them, with leading empty lines.
    std::size_t max_head_size = std::size_t{64} * 1024;
    std::size_t max_header_count = 128;
    // The body after chunked decoding; Content-Length above it is refused at the head. A body
    // read until the connection closes is reported up to the limit, then the next byte fails.
    std::uint64_t max_body_size = std::uint64_t{64} * 1024 * 1024;
    // The trailer fields after a chunked body, with their line ends.
    std::size_t max_trailer_size = std::size_t{16} * 1024;
};

// The longest chunk size line, extensions and CRLF included.
inline constexpr std::size_t kMaxChunkLine = 4096;

enum class ParseStatus : std::uint8_t {
    need_more, // everything given was consumed; parse() wants more input
    head,      // the head is complete: request() / response() hold it
    body,      // ParseResult::body is a piece of the body
    complete,  // the message is complete
};

struct ParseResult {
    ParseStatus status = ParseStatus::need_more;
    // Bytes of the input used, framing included; the rest belongs to later calls.
    std::size_t consumed = 0;
    // For ParseStatus::body: the piece, inside the input given.
    std::string_view body = {}; // NOLINT(readability-redundant-member-init)
};

namespace detail {

// The state machine both parsers share.
class ParserCore {
public:
    DEGITX_API ParserCore(bool requests, const ParserLimits& limits);

    [[nodiscard]] DEGITX_API Result<ParseResult> parse(std::string_view input);
    [[nodiscard]] DEGITX_API Result<bool> finish();
    DEGITX_API void reset() noexcept;
    DEGITX_API void set_request_method(std::string_view method) noexcept;

    [[nodiscard]] DEGITX_API bool idle() const noexcept;
    [[nodiscard]] bool keep_alive() const noexcept { return keep_alive_; }
    [[nodiscard]] bool upgraded() const noexcept { return state_ == State::upgraded; }
    [[nodiscard]] DEGITX_API std::optional<std::uint64_t> content_length() const noexcept;
    [[nodiscard]] bool chunked() const noexcept { return framing_ == Framing::chunked; }
    [[nodiscard]] int error_status() const noexcept { return error_status_; }

    Request request;
    Response response;
    Headers trailers;

private:
    enum class State : std::uint8_t {
        head,
        length_body,
        close_body,
        chunk_line,
        chunk_data,
        chunk_data_end,
        trailers,
        complete,
        upgraded,
        closed,
        failed,
    };
    enum class Framing : std::uint8_t {
        none,
        length,
        chunked,
        until_close
    };

    [[nodiscard]] DEGITX_API Result<ParseResult> step(std::string_view input);
    [[nodiscard]] DEGITX_API int status_for(Errc code) const noexcept;
    [[nodiscard]] DEGITX_API Result<ParseResult> read_head(std::string_view input);
    [[nodiscard]] DEGITX_API Result<ParseResult> read_chunked(std::string_view input);
    [[nodiscard]] DEGITX_API Status parse_head();
    [[nodiscard]] DEGITX_API Status parse_request_line(std::string_view line);
    [[nodiscard]] DEGITX_API Status parse_status_line(std::string_view line);
    // Parses the field lines of `text` from `begin` into `headers`, which takes the text.
    [[nodiscard]] DEGITX_API static Status parse_fields(std::string& text, std::size_t begin,
                                                        Headers& headers, bool allow_fold);
    [[nodiscard]] DEGITX_API Status decide_request_framing();
    [[nodiscard]] DEGITX_API Status decide_response_framing();
    [[nodiscard]] DEGITX_API Result<bool> transfer_chunked(const Headers& headers) const;
    [[nodiscard]] DEGITX_API Status read_content_length(const Headers& headers);
    [[nodiscard]] DEGITX_API Status parse_chunk_line();
    [[nodiscard]] DEGITX_API ParseResult complete_message(std::size_t consumed) noexcept;
    DEGITX_API void start_message() noexcept;

    ParserLimits limits_;
    bool requests_;
    State state_ = State::head;
    Framing framing_ = Framing::none;
    bool keep_alive_ = false;
    bool head_request_ = false;    // responses: the request was HEAD
    bool connect_request_ = false; // responses: the request was CONNECT
    bool upgrade_after_ = false;   // the connection changes protocol after this message

    // The head (or the trailer section) as received, and where its current line starts.
    std::string text_;
    std::size_t line_start_ = 0;
    std::size_t line_count_ = 0;
    std::size_t skipped_ = 0; // empty lines before a request line

    std::string chunk_line_;
    std::uint64_t length_ = 0;    // Content-Length (0 without a body)
    std::uint64_t remaining_ = 0; // of a Content-Length body or of the current chunk
    std::uint64_t body_size_ = 0;
    std::uint8_t crlf_seen_ = 0; // after chunk data
    int status_hint_ = 0;        // the status for the error being returned, if not by its code
    int error_status_ = 0;
};

} // namespace detail

// The parsers below share their behaviour (see the file comment). Accessors for the current
// message are valid from its `head` event until the next message's head.

class RequestParser {
public:
    explicit RequestParser(const ParserLimits& limits = {}) : core_(true, limits) {}

    [[nodiscard]] Result<ParseResult> parse(std::string_view input) { return core_.parse(input); }
    // The peer closed the connection. false: between messages, as expected; true: that ended a
    // message whose `complete` parse() had not reported yet (handle it as `complete`);
    // Errc::protocol_error in the middle of a message. After it parse() returns
    // Errc::invalid_state until reset().
    [[nodiscard]] Result<bool> finish() { return core_.finish(); }
    // Ready for a new connection: forgets all state, errors included.
    void reset() noexcept { core_.reset(); }

    [[nodiscard]] const Request& request() const noexcept { return core_.request; }
    [[nodiscard]] Request take_request() noexcept { return std::move(core_.request); }
    // Of a chunked body, after it is complete.
    [[nodiscard]] const Headers& trailers() const noexcept { return core_.trailers; }

    // After the head: whether the connection may carry another request (HTTP/1.1 without
    // "Connection: close", HTTP/1.0 with "Connection: keep-alive").
    [[nodiscard]] bool keep_alive() const noexcept { return core_.keep_alive(); }
    // After the head: the body's length, or nullopt for a chunked body.
    [[nodiscard]] std::optional<std::uint64_t> content_length() const noexcept {
        return core_.content_length();
    }
    [[nodiscard]] bool chunked() const noexcept { return core_.chunked(); }
    // No byte of a next request has arrived (between requests, or none yet).
    [[nodiscard]] bool idle() const noexcept { return core_.idle(); }

    // After parse() failed: the status a server answers with before closing the connection —
    // 400 (malformed), 413 (body or chunk line too large), 414 (request line too long), 431
    // (head or trailers too large, too many fields), 501 (transfer coding), 505 (version).
    // 0 if parse() has not failed since the last reset().
    [[nodiscard]] int error_status() const noexcept { return core_.error_status(); }

private:
    detail::ParserCore core_;
};

class ResponseParser {
public:
    explicit ResponseParser(const ParserLimits& limits = {}) : core_(false, limits) {}

    // The method of the request the next responses answer (GET until set): a response to HEAD
    // has no body, and a 2xx response to CONNECT turns the connection into a tunnel.
    void set_request_method(std::string_view method) noexcept { core_.set_request_method(method); }

    [[nodiscard]] Result<ParseResult> parse(std::string_view input) { return core_.parse(input); }
    // The peer closed the connection. true: that completed a body that runs until the close
    // (handle it as `complete`); false: between messages; Errc::protocol_error in the middle of
    // a message. After it parse() returns Errc::invalid_state until reset().
    [[nodiscard]] Result<bool> finish() { return core_.finish(); }
    void reset() noexcept { core_.reset(); }

    [[nodiscard]] const Response& response() const noexcept { return core_.response; }
    [[nodiscard]] Response take_response() noexcept { return std::move(core_.response); }
    [[nodiscard]] const Headers& trailers() const noexcept { return core_.trailers; }

    // After the head: whether the connection may carry another request. A body running until
    // the close, and a message framed in a way RFC 9112 says to close after, make it false.
    [[nodiscard]] bool keep_alive() const noexcept { return core_.keep_alive(); }
    // After the head: the body's length (0 when it has none), or nullopt for a chunked body or
    // one that runs until the close.
    [[nodiscard]] std::optional<std::uint64_t> content_length() const noexcept {
        return core_.content_length();
    }
    [[nodiscard]] bool chunked() const noexcept { return core_.chunked(); }
    [[nodiscard]] bool idle() const noexcept { return core_.idle(); }
    // After a 101 response, or a 2xx response to CONNECT, is complete: the bytes after it belong
    // to another protocol, and parse() takes none of them (Errc::invalid_state).
    [[nodiscard]] bool upgraded() const noexcept { return core_.upgraded(); }

    // 1xx responses other than 101 are informational: each is a message of its own (head, then
    // complete) before the final response to the same request.

private:
    detail::ParserCore core_;
};

} // namespace degitx::http
