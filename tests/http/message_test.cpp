// Writing messages: exact bytes, refusing what could inject a line, and parsing back what was
// written.

#include <degitx/http/message.hpp>
#include <degitx/http/parser.hpp>

#include <gtest/gtest.h>

#include <cstdint>
#include <string>
#include <string_view>

#include "http/parse_driver.hpp"

namespace degitx::http::test {
namespace {

TEST(MessageTest, WritesRequestHeads) {
    Request request{.method = "POST", .target = "/api/items?x=1"};
    ASSERT_TRUE(request.headers.add("Host", "example.com"));
    ASSERT_TRUE(request.headers.add("Content-Length", "2"));
    std::string out = "prefix|";
    ASSERT_TRUE(append_head(request, out));
    EXPECT_EQ(out, "prefix|POST /api/items?x=1 HTTP/1.1\r\nHost: example.com\r\n"
                   "Content-Length: 2\r\n\r\n");

    const Request old{.method = "GET", .target = "/", .version = Version::http_1_0};
    out.clear();
    ASSERT_TRUE(append_head(old, out));
    EXPECT_EQ(out, "GET / HTTP/1.0\r\n\r\n");
}

TEST(MessageTest, WritesResponseHeads) {
    Response response{.status = 404};
    ASSERT_TRUE(response.headers.add("Content-Length", "0"));
    std::string out;
    ASSERT_TRUE(append_head(response, out));
    EXPECT_EQ(out, "HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\n\r\n");

    out.clear();
    ASSERT_TRUE(append_head(Response{.status = 299}, out));
    EXPECT_EQ(out, "HTTP/1.1 299 \r\n\r\n");

    out.clear();
    ASSERT_TRUE(
        append_head(Response{.status = 200, .reason = "Fine", .version = Version::http_1_0}, out));
    EXPECT_EQ(out, "HTTP/1.0 200 Fine\r\n\r\n");

    EXPECT_EQ(reason_phrase(101), "Switching Protocols");
    EXPECT_EQ(reason_phrase(413), "Content Too Large");
    EXPECT_EQ(reason_phrase(505), "HTTP Version Not Supported");
    EXPECT_EQ(reason_phrase(418), "");
    EXPECT_EQ(reason_phrase(-1), "");
}

TEST(MessageTest, RefusesWhatCouldInjectALine) {
    std::string out;
    for (const Request& request : {
             Request{.method = ""},
             Request{.method = "GET /evil HTTP/1.1\r\nX:"},
             Request{.method = "G T"},
             Request{.target = ""},
             Request{.target = "/a b"},
             Request{.target = "/a\r\nX-Injected: 1"},
             Request{.target = "/caf\xC3\xA9"},
             Request{.target = "/a%2"},
         }) {
        const Status status = append_head(request, out);
        ASSERT_FALSE(status.has_value()) << request.method << " " << request.target;
        EXPECT_EQ(status.error().code(), Errc::invalid_argument);
    }
    for (const Response& response : {
             Response{.status = 99},
             Response{.status = 600},
             Response{.status = -200},
             Response{.status = 200, .reason = "OK\r\nX-Injected: 1"},
             Response{.status = 200, .reason = "O\nK"},
         }) {
        const Status status = append_head(response, out);
        ASSERT_FALSE(status.has_value()) << response.status;
        EXPECT_EQ(status.error().code(), Errc::invalid_argument);
    }
    EXPECT_TRUE(out.empty());
}

TEST(MessageTest, WritesChunkedBodies) {
    std::string out;
    append_chunk("hello", out);
    append_chunk("", out);
    append_chunk(std::string(300, 'x'), out);
    append_chunk_header(0x1234ABCD, out);
    EXPECT_EQ(out, "5\r\nhello\r\n12c\r\n" + std::string(300, 'x') + "\r\n1234abcd\r\n");

    out.clear();
    append_last_chunk({}, out);
    EXPECT_EQ(out, "0\r\n\r\n");
    Headers trailers;
    ASSERT_TRUE(trailers.add("Checksum", "abc"));
    out.clear();
    append_last_chunk(trailers, out);
    EXPECT_EQ(out, "0\r\nChecksum: abc\r\n\r\n");
}

TEST(MessageTest, WhatIsWrittenParsesBack) {
    Request request{.method = "PATCH", .target = "http://example.com:8080/a%20b?c=d"};
    ASSERT_TRUE(request.headers.add("Host", "example.com:8080"));
    ASSERT_TRUE(request.headers.add("Transfer-Encoding", "chunked"));
    ASSERT_TRUE(request.headers.add("X-Unicode", "caf\xC3\xA9"));
    std::string wire;
    ASSERT_TRUE(append_head(request, wire));
    append_chunk("first ", wire);
    append_chunk("second", wire);
    Headers trailers;
    ASSERT_TRUE(trailers.add("Done", "1"));
    append_last_chunk(trailers, wire);

    EXPECT_EQ(run_every_split<RequestParser>(wire),
              "head PATCH http://example.com:8080/a%20b?c=d HTTP/1.1 [Host=example.com:8080] "
              "[Transfer-Encoding=chunked] [X-Unicode=caf\xC3\xA9]\nkeep-alive\n"
              "body:first second\ncomplete [Done=1]\n");

    RequestParser parser;
    ASSERT_TRUE(parser.parse(wire));
    EXPECT_EQ(parser.request().method, request.method);
    EXPECT_EQ(parser.request().target, request.target);
    EXPECT_EQ(parser.request().headers, request.headers);

    Response response{.status = 201, .reason = "Made"};
    ASSERT_TRUE(response.headers.add("Content-Length", "4"));
    std::string reply;
    ASSERT_TRUE(append_head(response, reply));
    reply += "done";
    EXPECT_EQ(run_every_split<ResponseParser>(reply),
              "head HTTP/1.1 201 'Made' [Content-Length=4]\nkeep-alive\nbody:done\ncomplete\n");
}

} // namespace
} // namespace degitx::http::test
