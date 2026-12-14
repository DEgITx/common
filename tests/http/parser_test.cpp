// RequestParser and ResponseParser: framing, strictness, limits and lifecycle. Every valid input is
// also parsed in pieces of every size, which must not change the result.

#include <degitx/http/parser.hpp>

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include "http/parse_driver.hpp"

namespace degitx::http::test {
namespace {

using namespace std::string_literals;

std::string request_log(std::string_view input, const ParserLimits& limits = {}) {
    return run_every_split<RequestParser>(input, limits);
}

std::string response_log(std::string_view input, std::string_view method = "GET",
                         const ParserLimits& limits = {}) {
    return run_every_split<ResponseParser>(input, limits, method);
}

// The error code parsing `input` at once ends with ("" if none).
std::string request_error(std::string_view input, const ParserLimits& limits = {}) {
    RequestParser parser(limits);
    const std::string log = run(parser, input, input.size() + 1);
    const std::size_t at = log.find("error:");
    return at == std::string::npos ? std::string{} : log.substr(at + 6, log.size() - at - 7);
}

std::string response_error(std::string_view input, std::string_view method = "GET") {
    ResponseParser parser;
    parser.set_request_method(method);
    const std::string log = run(parser, input, input.size() + 1);
    const std::size_t at = log.find("error:");
    return at == std::string::npos ? std::string{} : log.substr(at + 6, log.size() - at - 7);
}

// --- requests -------------------------------------------------------------------------------

TEST(RequestParserTest, SimpleGet) {
    const std::string_view input = "GET /news/index.html?page=2 HTTP/1.1\r\n"
                                   "Host: example.com\r\n"
                                   "User-Agent: test/1.0\r\n"
                                   "Accept:  */*  \r\n"
                                   "\r\n";
    EXPECT_EQ(request_log(input), "head GET /news/index.html?page=2 HTTP/1.1 [Host=example.com] "
                                  "[User-Agent=test/1.0] [Accept=*/*]\n"
                                  "keep-alive\n"
                                  "complete\n");

    RequestParser parser;
    EXPECT_TRUE(parser.idle());
    const Result<ParseResult> head = parser.parse(input);
    ASSERT_TRUE(head.has_value());
    EXPECT_EQ(head->status, ParseStatus::head);
    EXPECT_EQ(head->consumed, input.size());
    EXPECT_FALSE(parser.idle());
    EXPECT_EQ(parser.content_length(), 0U);
    EXPECT_FALSE(parser.chunked());
    EXPECT_EQ(parser.request().headers.get("host"), "example.com");
    const Result<ParseResult> complete = parser.parse({});
    ASSERT_TRUE(complete.has_value());
    EXPECT_EQ(complete->status, ParseStatus::complete);
    EXPECT_EQ(complete->consumed, 0U);
    EXPECT_TRUE(parser.idle());

    const Request taken = parser.take_request();
    EXPECT_EQ(taken.method, "GET");
    EXPECT_EQ(taken.target, "/news/index.html?page=2");
    EXPECT_EQ(taken.version, Version::http_1_1);
    EXPECT_EQ(taken.headers.size(), 3U);
}

TEST(RequestParserTest, ContentLengthBodiesAndPipelining) {
    const std::string_view input = "POST /api HTTP/1.1\r\nHost: a\r\nContent-Length: 11\r\n\r\n"
                                   "hello world"
                                   "PUT /x HTTP/1.1\r\nHost: a\r\nContent-Length: 2, 2\r\n"
                                   "Content-Length: 2\r\n\r\nok"
                                   "GET / HTTP/1.1\r\nHost: a\r\n\r\n";
    EXPECT_EQ(request_log(input),
              "head POST /api HTTP/1.1 [Host=a] [Content-Length=11]\nkeep-alive\n"
              "body:hello world\ncomplete\n"
              "head PUT /x HTTP/1.1 [Host=a] [Content-Length=2, 2] [Content-Length=2]\n"
              "keep-alive\nbody:ok\ncomplete\n"
              "head GET / HTTP/1.1 [Host=a]\nkeep-alive\ncomplete\n");

    RequestParser parser;
    ASSERT_TRUE(
        parser.parse("POST / HTTP/1.1\r\nHost: a\r\nContent-Length: 5\r\n\r\n").has_value());
    EXPECT_EQ(parser.content_length(), 5U);
    // The body piece is a view into the input; only the body's bytes are consumed.
    const std::string_view rest = "abcdeGET";
    const Result<ParseResult> body = parser.parse(rest);
    ASSERT_TRUE(body.has_value());
    EXPECT_EQ(body->status, ParseStatus::body);
    EXPECT_EQ(body->consumed, 5U);
    EXPECT_EQ(body->body.data(), rest.data());
    EXPECT_EQ(body->body, "abcde");
}

TEST(RequestParserTest, ChunkedBodiesWithExtensionsAndTrailers) {
    const std::string_view input = "POST /upload HTTP/1.1\r\n"
                                   "Host: a\r\n"
                                   "Transfer-Encoding: chunked\r\n"
                                   "\r\n"
                                   "5\r\nhello\r\n"
                                   "1;name=value;flag\r\n \r\n"
                                   "A ; quoted=\"a \\\"b\\\" ;c\"\r\n0123456789\r\n"
                                   "000\r\n"
                                   "Checksum: abc\r\n"
                                   "X-Done: yes\r\n"
                                   "\r\n";
    EXPECT_EQ(request_log(input),
              "head POST /upload HTTP/1.1 [Host=a] [Transfer-Encoding=chunked]\n"
              "keep-alive\n"
              "body:hello 0123456789\n"
              "complete [Checksum=abc] [X-Done=yes]\n");

    RequestParser parser;
    ASSERT_TRUE(parser.parse(input.substr(0, input.find("5\r\n"))).has_value());
    EXPECT_TRUE(parser.chunked());
    EXPECT_EQ(parser.content_length(), std::nullopt);

    // Transfer codings ignore case; empty list elements do not count.
    EXPECT_EQ(request_log("POST / HTTP/1.1\r\nHost: a\r\nTransfer-Encoding: , CHUNKED\r\n\r\n"
                          "0\r\n\r\n"),
              "head POST / HTTP/1.1 [Host=a] [Transfer-Encoding=, CHUNKED]\nkeep-alive\n"
              "complete\n");
}

TEST(RequestParserTest, KeepAlive) {
    const auto keep_alive = [](std::string_view head) {
        RequestParser parser;
        const Result<ParseResult> step = parser.parse(head);
        EXPECT_TRUE(step.has_value() && step->status == ParseStatus::head) << head;
        return parser.keep_alive();
    };
    EXPECT_TRUE(keep_alive("GET / HTTP/1.1\r\nHost: a\r\n\r\n"));
    EXPECT_FALSE(keep_alive("GET / HTTP/1.1\r\nHost: a\r\nConnection: Upgrade, close\r\n\r\n"));
    EXPECT_FALSE(keep_alive("GET / HTTP/1.0\r\n\r\n"));
    EXPECT_TRUE(keep_alive("GET / HTTP/1.0\r\nConnection: Keep-Alive\r\n\r\n"));
    EXPECT_TRUE(keep_alive("GET / HTTP/1.1\r\nHost: a\r\nConnection: closed\r\n\r\n"));
}

TEST(RequestParserTest, VersionsAndTargetForms) {
    EXPECT_EQ(request_log("GET / HTTP/1.2\r\nHost: a\r\n\r\n"),
              "head GET / HTTP/1.1 [Host=a]\nkeep-alive\ncomplete\n");
    EXPECT_EQ(request_error("GET / HTTP/2.0\r\nHost: a\r\n\r\n"), "unsupported");
    EXPECT_EQ(request_error("GET / HTTP/0.9\r\n\r\n"), "unsupported");
    EXPECT_EQ(request_error("GET / http/1.1\r\nHost: a\r\n\r\n"), "parse_error");
    EXPECT_EQ(request_error("GET / HTTP/1.10\r\nHost: a\r\n\r\n"), "parse_error");
    EXPECT_EQ(request_error("GET / HTTP/1\r\nHost: a\r\n\r\n"), "parse_error");

    EXPECT_EQ(request_error("GET http://example.com/a?b HTTP/1.1\r\nHost: example.com\r\n\r\n"),
              "");
    EXPECT_EQ(request_error("GET http://[::1]:80/ HTTP/1.1\r\nHost: [::1]\r\n\r\n"), "");
    EXPECT_EQ(request_error("OPTIONS * HTTP/1.1\r\nHost: a\r\n\r\n"), "");
    EXPECT_EQ(request_error("CONNECT example.com:443 HTTP/1.1\r\nHost: example.com\r\n\r\n"), "");
    EXPECT_EQ(request_error("GET /a%20b HTTP/1.1\r\nHost: a\r\n\r\n"), "");

    for (const std::string_view target :
         {"*", "index.html", "/a b", "/a#frag", "/a%2", "/a%zz", "/caf\xC3\xA9", "/a|b", "/a\"b",
          "/a{b}", "/a\\b", "1http://x/"}) {
        EXPECT_EQ(request_error(std::string("GET ") + std::string(target) +
                                " HTTP/1.1\r\nHost: a\r\n\r\n"),
                  "parse_error")
            << target;
    }
    for (const std::string_view target : {"/path", "example.com", ":443", "example.com:",
                                          "example.com:123456", "user@example.com:443"}) {
        EXPECT_EQ(request_error(std::string("CONNECT ") + std::string(target) +
                                " HTTP/1.1\r\nHost: a\r\n\r\n"),
                  "parse_error")
            << target;
    }
}

TEST(RequestParserTest, SkipsEmptyLinesBeforeTheRequestLine) {
    EXPECT_EQ(request_log("\r\n\r\nGET / HTTP/1.1\r\nHost: a\r\n\r\n"),
              "head GET / HTTP/1.1 [Host=a]\nkeep-alive\ncomplete\n");
    RequestParser parser;
    ASSERT_TRUE(parser.parse("\r\n").has_value());
    EXPECT_FALSE(parser.idle());
}

TEST(RequestParserTest, ValuesKeepObsTextAndLoseSurroundingWhitespace) {
    EXPECT_EQ(request_log("GET / HTTP/1.1\r\nHost: a\r\nX-Name: \t caf\xC3\xA9 au lait\t\r\n"
                          "X-Empty:\r\nX-Spaces:   \r\n\r\n"),
              "head GET / HTTP/1.1 [Host=a] [X-Name=caf\xC3\xA9 au lait] [X-Empty=] [X-Spaces=]\n"
              "keep-alive\ncomplete\n");
}

TEST(RequestParserTest, RejectsMalformedHeads) {
    const std::string_view host = "Host: a\r\n";
    for (const std::string& input : {
             "GET / HTTP/1.1\nHost: a\r\n\r\n"s,                 // bare LF
             "GET / HTTP/1.1\r\nHost: a\n\r\n"s,                 // bare LF
             "GET / HTTP/1.1\r\nHost: a\r\n\n"s,                 // bare LF ending the head
             "GET / HTTP/1.1\r\nHost: a\r\nX: a\rb\r\n\r\n"s,    // bare CR
             "GET / HTTP/1.1\r\nHost: a\r\nX: a\r\n b\r\n\r\n"s, // obs-fold in a request
             "GET / HTTP/1.1\r\nHost : a\r\n\r\n"s,              // space before the colon
             "GET / HTTP/1.1\r\n: a\r\n" + std::string(host) + "\r\n",
             "GET / HTTP/1.1\r\nno colon\r\n" + std::string(host) + "\r\n",
             "GET / HTTP/1.1\r\nX(y): a\r\n" + std::string(host) + "\r\n",
             "GET / HTTP/1.1\r\nX: a\0b\r\n"s + std::string(host) + "\r\n",
             "GET / HTTP/1.1\r\nX: a\x7F\r\n" + std::string(host) + "\r\n",
             "GET / HTTP/1.1\r\nX: \x01\r\n" + std::string(host) + "\r\n",
             "GE(T / HTTP/1.1\r\n" + std::string(host) + "\r\n",
             "GET  / HTTP/1.1\r\n" + std::string(host) + "\r\n",
             "GET / HTTP/1.1 \r\n" + std::string(host) + "\r\n",
             "GET /\r\n" + std::string(host) + "\r\n",
             " GET / HTTP/1.1\r\n" + std::string(host) + "\r\n",
             "GET / HTTP/1.1\r\n\r\n"s,                       // no Host
             "GET / HTTP/1.1\r\nHost: a\r\nHost: b\r\n\r\n"s, // two Hosts
             "GET / HTTP/1.0\r\nHost: a\r\nHost: a\r\n\r\n"s, // two Hosts
         }) {
        EXPECT_EQ(request_error(input), "parse_error") << input;
    }
    EXPECT_EQ(request_error("GET / HTTP/1.0\r\n\r\n"), ""); // Host is optional in HTTP/1.0
}

TEST(RequestParserTest, RejectsAmbiguousFraming) {
    const auto error = [](std::string_view fields) {
        return request_error("POST / HTTP/1.1\r\nHost: a\r\n" + std::string(fields) + "\r\n");
    };
    EXPECT_EQ(error("Transfer-Encoding: chunked\r\nContent-Length: 5\r\n"), "parse_error");
    EXPECT_EQ(error("Content-Length: 5\r\nTransfer-Encoding: chunked\r\n"), "parse_error");
    EXPECT_EQ(request_error("POST / HTTP/1.0\r\nTransfer-Encoding: chunked\r\n\r\n"),
              "parse_error");
    EXPECT_EQ(error("Transfer-Encoding: gzip\r\n"), "parse_error");
    EXPECT_EQ(error("Transfer-Encoding: chunked, gzip\r\n"), "parse_error");
    EXPECT_EQ(error("Transfer-Encoding: chunked\r\nTransfer-Encoding: chunked\r\n"), "parse_error");
    EXPECT_EQ(error("Transfer-Encoding: chunked, chunked\r\n"), "parse_error");
    EXPECT_EQ(error("Transfer-Encoding: \r\n"), "parse_error");
    EXPECT_EQ(error("Transfer-Encoding: gzip, chunked\r\n"), "unsupported");
    EXPECT_EQ(error("Transfer-Encoding: chunked;x=1\r\n"), "parse_error");

    for (const std::string_view length :
         {"12a", "-1", "+5", "", "5 5", "0x10", "5,", ",5", "18446744073709551616", "1, 2"}) {
        EXPECT_EQ(error("Content-Length: " + std::string(length) + "\r\n"), "parse_error")
            << length;
    }
    EXPECT_EQ(error("Content-Length: 1\r\nContent-Length: 2\r\n"), "parse_error");
    EXPECT_EQ(error("Content-Length: 0005\r\n"), "");
    EXPECT_EQ(error("Content-Length: 18446744073709551615\r\n"), "limit_exceeded");
}

TEST(RequestParserTest, RejectsMalformedChunks) {
    const std::string head = "POST / HTTP/1.1\r\nHost: a\r\nTransfer-Encoding: chunked\r\n\r\n";
    for (const std::string_view body : {
             "5\r\nhelloXX0\r\n\r\n",         // no CRLF after the data (dx did not check)
             "5\r\nhello\n0\r\n\r\n",         // LF only
             "5\nhello\r\n0\r\n\r\n",         // bare LF in the size line
             "\r\n",                          // no size
             "x\r\n",                         // no size
             "-5\r\n",                        // no size
             "10000000000000000\r\n",         // 2^64
             "5 \r\nhello\r\n0\r\n\r\n",      // whitespace without an extension
             "5;\r\nhello\r\n0\r\n\r\n",      // extension without a name
             "5;a=\r\nhello\r\n0\r\n\r\n",    // extension without a value
             "5;a=\"b\r\nhello\r\n0\r\n\r\n", // unterminated quoted string
             "5;a=b c\r\nhello\r\n0\r\n\r\n", // junk after the value
             "5;a=\"\x01\"\r\nhello\r\n0\r\n\r\n",
             "0\r\nX: a\r\n b\r\n\r\n", // obs-fold in a trailer
             "0\r\nX : a\r\n\r\n",
             "0\r\n\n",
         }) {
        EXPECT_EQ(request_error(head + std::string(body)), "parse_error") << body;
    }
    EXPECT_EQ(request_error(head + "ffffffffffffffff\r\n"), "limit_exceeded");
}

TEST(RequestParserTest, Limits) {
    const ParserLimits limits{
        .max_head_size = 64, .max_header_count = 3, .max_body_size = 10, .max_trailer_size = 16};
    const std::string fits = "GET / HTTP/1.1\r\nHost: a\r\nB: 1\r\nC: 22\r\n\r\n";
    EXPECT_EQ(request_error(fits, limits), "");
    EXPECT_EQ(request_error("GET / HTTP/1.1\r\nHost: a\r\nB: 1\r\nC: 2\r\nD: 3\r\n\r\n", limits),
              "limit_exceeded");
    // Head size, the end of the head and empty lines before it included.
    const std::string exactly =
        "GET / HTTP/1.1\r\nHost: a\r\nX: " + std::string(32, 'x') + "\r\n\r\n";
    ASSERT_EQ(exactly.size(), 64U);
    EXPECT_EQ(request_error(exactly, limits), "");
    EXPECT_EQ(request_error("\r\n" + exactly, limits), "limit_exceeded");
    EXPECT_EQ(request_error(std::string(65, 'G'), limits), "limit_exceeded");

    const std::string post = "POST / HTTP/1.1\r\nHost: a\r\n";
    EXPECT_EQ(request_error(post + "Content-Length: 10\r\n\r\n0123456789", limits), "");
    EXPECT_EQ(request_error(post + "Content-Length: 11\r\n\r\n", limits), "limit_exceeded");
    const std::string chunked = post + "Transfer-Encoding: chunked\r\n\r\n";
    EXPECT_EQ(request_error(chunked + "5\r\n01234\r\n5\r\n56789\r\n0\r\n\r\n", limits), "");
    EXPECT_EQ(request_error(chunked + "5\r\n01234\r\n6\r\n", limits), "limit_exceeded");
    EXPECT_EQ(request_error(chunked + "0\r\nX: 0123456789\r\n\r\n", limits), "limit_exceeded");
    EXPECT_EQ(request_error(chunked + "0\r\nA: 1\r\nB: 2\r\nC: 3\r\nD: 4\r\n\r\n",
                            ParserLimits{.max_header_count = 3}),
              "limit_exceeded");
    EXPECT_EQ(request_error(chunked + "1;" + std::string(kMaxChunkLine, 'x') + "\r\n"),
              "limit_exceeded");
}

TEST(RequestParserTest, ErrorsStickUntilReset) {
    RequestParser parser;
    const Result<ParseResult> bad = parser.parse("GET / HTTP/1.1\nHost: a\r\n\r\n");
    ASSERT_FALSE(bad.has_value());
    EXPECT_EQ(bad.error().code(), Errc::parse_error);
    const Result<ParseResult> after = parser.parse("GET / HTTP/1.1\r\nHost: a\r\n\r\n");
    ASSERT_FALSE(after.has_value());
    EXPECT_EQ(after.error().code(), Errc::invalid_state);

    parser.reset();
    EXPECT_TRUE(parser.idle());
    const Result<ParseResult> good = parser.parse("GET / HTTP/1.1\r\nHost: a\r\n\r\n");
    ASSERT_TRUE(good.has_value());
    EXPECT_EQ(good->status, ParseStatus::head);
}

// The status a server answers a failed request with: parses `input` (in one piece) until an
// error, then returns parser.error_status().
int error_status(std::string_view input, const ParserLimits& limits = {}) {
    RequestParser parser(limits);
    while (true) {
        const Result<ParseResult> step = parser.parse(input);
        if (!step) {
            return parser.error_status();
        }
        if (step->status == ParseStatus::need_more) {
            return 0;
        }
        input.remove_prefix(step->consumed);
    }
}

TEST(RequestParserTest, ErrorStatusForServers) {
    EXPECT_EQ(error_status("GET / HTTP/1.1\r\nHost: a\r\n\r\n"), 0);
    EXPECT_EQ(error_status("GET / HTTP/1.1\nHost: a\r\n\r\n"), 400);
    EXPECT_EQ(error_status("GET / HTTP/1.1\r\n\r\n"), 400); // no Host
    EXPECT_EQ(error_status("GET / HTTP/2.0\r\nHost: a\r\n\r\n"), 505);
    EXPECT_EQ(error_status("GET / HTTP/x.1\r\nHost: a\r\n\r\n"), 400);
    EXPECT_EQ(
        error_status("POST / HTTP/1.1\r\nHost: a\r\nTransfer-Encoding: gzip, chunked\r\n\r\n"),
        501);

    const ParserLimits small{
        .max_head_size = 64, .max_header_count = 2, .max_body_size = 8, .max_trailer_size = 16};
    EXPECT_EQ(error_status("GET /" + std::string(80, 'a') + " HTTP/1.1\r\n", small), 414);
    EXPECT_EQ(error_status("GET / HTTP/1.1\r\nHost: a\r\nX: " + std::string(60, 'b'), small), 431);
    EXPECT_EQ(error_status("GET / HTTP/1.1\r\nHost: a\r\nA: 1\r\nB: 2\r\n\r\n", small), 431);
    EXPECT_EQ(error_status("POST / HTTP/1.1\r\nHost: a\r\nContent-Length: 9\r\n\r\n", small), 413);
    EXPECT_EQ(error_status("POST / HTTP/1.1\r\nHost: a\r\nTransfer-Encoding: chunked\r\n\r\n"
                           "9\r\n123456789\r\n",
                           small),
              413);
    EXPECT_EQ(error_status("POST / HTTP/1.1\r\nHost: a\r\nTransfer-Encoding: chunked\r\n\r\n"
                           "0\r\nX: " +
                               std::string(40, 'c') + "\r\n\r\n",
                           small),
              431);

    // Sticky until reset().
    RequestParser parser;
    ASSERT_FALSE(parser.parse("GET / HTTP/3.0\r\nHost: a\r\n\r\n").has_value());
    EXPECT_FALSE(parser.parse("x").has_value());
    EXPECT_EQ(parser.error_status(), 505);
    parser.reset();
    EXPECT_EQ(parser.error_status(), 0);
}

TEST(RequestParserTest, Finish) {
    {
        RequestParser parser;
        const Result<bool> idle = parser.finish();
        ASSERT_TRUE(idle.has_value());
        EXPECT_FALSE(*idle);
        const Result<ParseResult> after = parser.parse("GET / HTTP/1.1\r\n");
        ASSERT_FALSE(after.has_value());
        EXPECT_EQ(after.error().code(), Errc::invalid_state);
    }
    for (const std::string_view cut :
         {"G", "GET / HTTP/1.1\r\nHost: a\r\n",
          "POST / HTTP/1.1\r\nHost: a\r\nContent-Length: 3\r\n\r\nab", "\r\n"}) {
        RequestParser parser;
        std::string_view input = cut;
        for (;;) {
            const Result<ParseResult> step = parser.parse(input);
            ASSERT_TRUE(step.has_value());
            input.remove_prefix(step->consumed);
            if (step->status == ParseStatus::need_more) {
                break;
            }
        }
        const Result<bool> end = parser.finish();
        ASSERT_FALSE(end.has_value()) << cut;
        EXPECT_EQ(end.error().code(), Errc::protocol_error);
    }
    {
        // The body's last byte arrived but parse() has not reported `complete` yet.
        RequestParser parser;
        ASSERT_TRUE(parser.parse("POST / HTTP/1.1\r\nHost: a\r\nContent-Length: 1\r\n\r\n"));
        ASSERT_TRUE(parser.parse("x"));
        const Result<bool> end = parser.finish();
        ASSERT_TRUE(end.has_value());
        EXPECT_TRUE(*end);
    }
}

// --- responses ------------------------------------------------------------------------------

TEST(ResponseParserTest, ContentLengthAndChunkedBodies) {
    EXPECT_EQ(response_log("HTTP/1.1 200 OK\r\nContent-Length: 5\r\nServer: s\r\n\r\nhello"
                           "HTTP/1.1 404 Not Found\r\nTransfer-Encoding: chunked\r\n\r\n"
                           "3\r\nabc\r\n0\r\nX-Trailer: t\r\n\r\n"),
              "head HTTP/1.1 200 'OK' [Content-Length=5] [Server=s]\nkeep-alive\n"
              "body:hello\ncomplete\n"
              "head HTTP/1.1 404 'Not Found' [Transfer-Encoding=chunked]\nkeep-alive\n"
              "body:abc\ncomplete [X-Trailer=t]\n");
}

TEST(ResponseParserTest, StatusLines) {
    EXPECT_EQ(response_log("HTTP/1.1 200\r\nContent-Length: 0\r\n\r\n"),
              "head HTTP/1.1 200 '' [Content-Length=0]\nkeep-alive\ncomplete\n");
    EXPECT_EQ(response_log("HTTP/1.0 299 \r\nContent-Length: 0\r\n\r\n"),
              "head HTTP/1.0 299 '' [Content-Length=0]\nclose\ncomplete\n");
    EXPECT_EQ(response_log("HTTP/1.1 500 Very \t Bad\xFF\r\nContent-Length: 0\r\n\r\n"),
              "head HTTP/1.1 500 'Very \t Bad\xFF' [Content-Length=0]\nkeep-alive\ncomplete\n");
    for (const std::string_view line :
         {"HTTP/1.1 2000 OK", "HTTP/1.1 099 x", "HTTP/1.1 600 x", "HTTP/1.1 20 OK",
          "HTTP/1.1  200 OK", "HTTP/1.1 200OK", "HTTP/1.1 2x0 OK", "HTTP/1.1 200 O\x01K",
          "http/1.1 200 OK", "HTTP/1.1"}) {
        EXPECT_EQ(response_error(std::string(line) + "\r\nContent-Length: 0\r\n\r\n"),
                  "parse_error")
            << line;
    }
    EXPECT_EQ(response_error("HTTP/2.0 200 OK\r\n\r\n"), "unsupported");
    EXPECT_EQ(response_error("\r\nHTTP/1.1 200 OK\r\n\r\n"), "parse_error");
}

TEST(ResponseParserTest, BodyUntilClose) {
    ResponseParser parser;
    ASSERT_TRUE(parser.parse("HTTP/1.1 200 OK\r\nConnection: keep-alive\r\n\r\n"));
    EXPECT_FALSE(parser.keep_alive());
    EXPECT_EQ(parser.content_length(), std::nullopt);
    const Result<ParseResult> body = parser.parse("everything until the close");
    ASSERT_TRUE(body.has_value());
    EXPECT_EQ(body->status, ParseStatus::body);
    EXPECT_EQ(body->body, "everything until the close");
    const Result<bool> end = parser.finish();
    ASSERT_TRUE(end.has_value());
    EXPECT_TRUE(*end);

    ResponseParser limited(ParserLimits{.max_body_size = 4});
    ASSERT_TRUE(limited.parse("HTTP/1.1 200 OK\r\n\r\n"));
    ASSERT_TRUE(limited.parse("1234"));
    const Result<ParseResult> over = limited.parse("5");
    ASSERT_FALSE(over.has_value());
    EXPECT_EQ(over.error().code(), Errc::limit_exceeded);

    // At once, the bytes up to the limit are still body before the error, as in pieces above
    // (found by the response fuzzer).
    ResponseParser at_once(ParserLimits{.max_body_size = 4});
    ASSERT_TRUE(at_once.parse("HTTP/1.1 200 OK\r\n\r\n"));
    const Result<ParseResult> first = at_once.parse("12345");
    ASSERT_TRUE(first.has_value());
    EXPECT_EQ(first->status, ParseStatus::body);
    EXPECT_EQ(first->body, "1234");
    const Result<ParseResult> rest = at_once.parse("5");
    ASSERT_FALSE(rest.has_value());
    EXPECT_EQ(rest.error().code(), Errc::limit_exceeded);
}

TEST(ResponseParserTest, ResponsesWithoutBodies) {
    // HEAD: Content-Length describes the body a GET would get.
    EXPECT_EQ(response_log("HTTP/1.1 200 OK\r\nContent-Length: 100\r\n\r\n"
                           "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n",
                           "HEAD"),
              "head HTTP/1.1 200 'OK' [Content-Length=100]\nkeep-alive\ncomplete\n"
              "head HTTP/1.1 200 'OK' [Transfer-Encoding=chunked]\nkeep-alive\ncomplete\n");
    EXPECT_EQ(response_log("HTTP/1.1 204 No Content\r\nContent-Length: 7\r\n\r\n"
                           "HTTP/1.1 304 Not Modified\r\nContent-Length: 7\r\n\r\n"),
              "head HTTP/1.1 204 'No Content' [Content-Length=7]\nkeep-alive\ncomplete\n"
              "head HTTP/1.1 304 'Not Modified' [Content-Length=7]\nkeep-alive\ncomplete\n");
    // Informational responses come before the final one.
    EXPECT_EQ(response_log("HTTP/1.1 100 Continue\r\n\r\n"
                           "HTTP/1.1 103 Early Hints\r\nLink: </a.css>\r\n\r\n"
                           "HTTP/1.1 200 OK\r\nContent-Length: 2\r\n\r\nok"),
              "head HTTP/1.1 100 'Continue'\nkeep-alive\ncomplete\n"
              "head HTTP/1.1 103 'Early Hints' [Link=</a.css>]\nkeep-alive\ncomplete\n"
              "head HTTP/1.1 200 'OK' [Content-Length=2]\nkeep-alive\nbody:ok\ncomplete\n");

    ResponseParser parser;
    parser.set_request_method("HEAD");
    ASSERT_TRUE(parser.parse("HTTP/1.1 200 OK\r\nContent-Length: 100\r\n\r\n"));
    EXPECT_EQ(parser.content_length(), 0U);
}

TEST(ResponseParserTest, UpgradesStopTheParser) {
    const std::string_view switching = "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\n"
                                       "Connection: Upgrade\r\n\r\n\x81\x05hello";
    EXPECT_EQ(response_log(switching),
              "head HTTP/1.1 101 'Switching Protocols' [Upgrade=websocket] [Connection=Upgrade]\n"
              "close\ncomplete\nrest:7\n");
    ResponseParser parser;
    const Result<ParseResult> head = parser.parse(switching);
    ASSERT_TRUE(head.has_value());
    EXPECT_EQ(head->consumed, switching.size() - 7);
    const Result<ParseResult> complete = parser.parse(switching.substr(head->consumed));
    ASSERT_TRUE(complete.has_value());
    EXPECT_EQ(complete->status, ParseStatus::complete);
    EXPECT_EQ(complete->consumed, 0U);
    EXPECT_TRUE(parser.upgraded());
    const Result<ParseResult> after = parser.parse(switching.substr(head->consumed));
    ASSERT_FALSE(after.has_value());
    EXPECT_EQ(after.error().code(), Errc::invalid_state);

    EXPECT_EQ(response_log("HTTP/1.1 200 Connection established\r\n\r\ntunnel", "CONNECT"),
              "head HTTP/1.1 200 'Connection established'\nclose\ncomplete\nrest:6\n");
    EXPECT_EQ(response_log("HTTP/1.1 407 Proxy Auth\r\nContent-Length: 2\r\n\r\nno", "CONNECT"),
              "head HTTP/1.1 407 'Proxy Auth' [Content-Length=2]\nkeep-alive\nbody:no\ncomplete\n");
}

TEST(ResponseParserTest, ObsFoldBecomesSpaces) {
    EXPECT_EQ(response_log("HTTP/1.1 200 OK\r\nX-Long: first\r\n second\r\n\t third \r\n"
                           "X-Empty:\r\n  late\r\nContent-Length: 0\r\n\r\n"),
              "head HTTP/1.1 200 'OK' [X-Long=first   second  \t third] [X-Empty=late] "
              "[Content-Length=0]\nkeep-alive\ncomplete\n");
    EXPECT_EQ(response_error("HTTP/1.1 200 OK\r\n folded first\r\n\r\n"), "parse_error");
}

TEST(ResponseParserTest, Framing) {
    // Transfer-Encoding wins over Content-Length, and the connection is not reused after it.
    EXPECT_EQ(response_log("HTTP/1.1 200 OK\r\nContent-Length: 100\r\nTransfer-Encoding: chunked"
                           "\r\n\r\n2\r\nok\r\n0\r\n\r\n"),
              "head HTTP/1.1 200 'OK' [Content-Length=100] [Transfer-Encoding=chunked]\nclose\n"
              "body:ok\ncomplete\n");
    EXPECT_EQ(response_log("HTTP/1.0 200 OK\r\nConnection: keep-alive\r\n"
                           "Transfer-Encoding: chunked\r\n\r\n0\r\n\r\n"),
              "head HTTP/1.0 200 'OK' [Connection=keep-alive] [Transfer-Encoding=chunked]\nclose\n"
              "complete\n");
    EXPECT_EQ(response_error("HTTP/1.1 200 OK\r\nTransfer-Encoding: gzip\r\n\r\n"), "unsupported");
    EXPECT_EQ(response_error("HTTP/1.1 200 OK\r\nTransfer-Encoding: gzip, chunked\r\n\r\n"),
              "unsupported");
    EXPECT_EQ(response_error("HTTP/1.1 200 OK\r\nContent-Length: 1\r\nContent-Length: 2\r\n\r\n"),
              "parse_error");

    ResponseParser parser;
    ASSERT_TRUE(parser.parse("HTTP/1.1 200 OK\r\nContent-Length: 3\r\n\r\nab"));
    ASSERT_TRUE(parser.parse("ab"));
    const Result<bool> end = parser.finish();
    ASSERT_FALSE(end.has_value());
    EXPECT_EQ(end.error().code(), Errc::protocol_error);
}

} // namespace
} // namespace degitx::http::test
