// The WebSocket opening handshake: the accept key of RFC 6455's example, requests a server
// accepts or refuses, and responses a client accepts or refuses.

#include <degitx/core/encoding.hpp>
#include <degitx/http/message.hpp>
#include <degitx/ws/handshake.hpp>

#include <gtest/gtest.h>

#include <array>
#include <string>
#include <string_view>

namespace degitx::ws {
namespace {

constexpr std::string_view kSampleKey = "dGhlIHNhbXBsZSBub25jZQ==";

http::Request upgrade_request(std::string_view key = kSampleKey) {
    http::Request request{.target = "/chat"};
    EXPECT_TRUE(request.headers.add("Host", "server.example.com"));
    EXPECT_TRUE(add_request_fields(request.headers, key));
    return request;
}

TEST(HandshakeTest, AcceptKeyOfTheRfcExample) {
    EXPECT_EQ(accept_key(kSampleKey), "s3pPLMBiTxaQ9kYGzzhZRbK+xOo=");
}

TEST(HandshakeTest, KeysAreRandom16Bytes) {
    const std::string a = make_key();
    const std::string b = make_key();
    EXPECT_EQ(a.size(), 24U);
    EXPECT_EQ(base64_decode(a).value().size(), 16U);
    EXPECT_NE(a, b);
}

TEST(HandshakeTest, ServerChecksTheRequest) {
    const http::Request request = upgrade_request();
    const Result<std::string_view> key = check_request(request);
    ASSERT_TRUE(key) << key.error().message();
    EXPECT_EQ(*key, kSampleKey);

    // Tokens in lists, any case.
    http::Request listed = upgrade_request();
    ASSERT_TRUE(listed.headers.set("Connection", "keep-alive, upgrade"));
    ASSERT_TRUE(listed.headers.set("Upgrade", "WebSocket"));
    EXPECT_TRUE(check_request(listed));

    const auto refused = [](http::Request r) {
        return check_request(r).error().code();
    };
    http::Request post = upgrade_request();
    post.method = "POST";
    EXPECT_EQ(refused(post), Errc::invalid_argument);
    http::Request old = upgrade_request();
    old.version = http::Version::http_1_0;
    EXPECT_EQ(refused(old), Errc::invalid_argument);
    http::Request no_upgrade = upgrade_request();
    no_upgrade.headers.remove("Upgrade");
    EXPECT_EQ(refused(no_upgrade), Errc::invalid_argument);
    http::Request no_connection = upgrade_request();
    ASSERT_TRUE(no_connection.headers.set("Connection", "keep-alive"));
    EXPECT_EQ(refused(no_connection), Errc::invalid_argument);
    http::Request version = upgrade_request();
    ASSERT_TRUE(version.headers.set("Sec-WebSocket-Version", "8"));
    EXPECT_EQ(refused(version), Errc::unsupported);
    http::Request no_version = upgrade_request();
    no_version.headers.remove("Sec-WebSocket-Version");
    EXPECT_EQ(refused(no_version), Errc::invalid_argument);
    EXPECT_EQ(refused(upgrade_request("c2hvcnQ=")), Errc::invalid_argument); // 5 bytes
    EXPECT_EQ(refused(upgrade_request("not base64!")), Errc::invalid_argument);
    http::Request two_keys = upgrade_request();
    ASSERT_TRUE(two_keys.headers.add("Sec-WebSocket-Key", kSampleKey));
    EXPECT_EQ(refused(two_keys), Errc::invalid_argument);
}

TEST(HandshakeTest, ServerAcceptsWithASubprotocol) {
    http::Request request = upgrade_request();
    const std::array<std::string, 2> offered{"chat.v2", "chat"};
    ASSERT_TRUE(add_request_fields(request.headers, kSampleKey, offered));
    EXPECT_EQ(request.headers.get("Sec-WebSocket-Protocol"), "chat.v2, chat");
    EXPECT_TRUE(offers_protocol(request, "chat"));
    EXPECT_FALSE(offers_protocol(request, "superchat"));

    const Result<http::Response> response = accept_response(kSampleKey, "chat");
    ASSERT_TRUE(response);
    EXPECT_EQ(response->status, 101);
    EXPECT_EQ(response->headers.get("Sec-WebSocket-Accept"), "s3pPLMBiTxaQ9kYGzzhZRbK+xOo=");
    EXPECT_EQ(response->headers.get("Upgrade"), "websocket");
    EXPECT_EQ(response->headers.get("Connection"), "Upgrade");
    EXPECT_EQ(response->headers.get("Sec-WebSocket-Protocol"), "chat");

    const Result<std::string> chosen = check_response(*response, kSampleKey, offered);
    ASSERT_TRUE(chosen) << chosen.error().message();
    EXPECT_EQ(*chosen, "chat");

    EXPECT_EQ(accept_response(kSampleKey, "two words").error().code(), Errc::invalid_argument);
    const std::array<std::string, 1> bad{"a,b"};
    EXPECT_EQ(add_request_fields(request.headers, kSampleKey, bad).error().code(),
              Errc::invalid_argument);
}

TEST(HandshakeTest, ClientChecksTheResponse) {
    const http::Response good = accept_response(kSampleKey).value();
    const Result<std::string> none = check_response(good, kSampleKey);
    ASSERT_TRUE(none);
    EXPECT_TRUE(none->empty());

    EXPECT_EQ(check_response(http::Response{.status = 403}, kSampleKey).error().code(),
              Errc::permission_denied);
    EXPECT_EQ(check_response(good, "AAAAAAAAAAAAAAAAAAAAAA==").error().code(),
              Errc::protocol_error);
    http::Response extension = good;
    ASSERT_TRUE(extension.headers.add("Sec-WebSocket-Extensions", "permessage-deflate"));
    EXPECT_EQ(check_response(extension, kSampleKey).error().code(), Errc::protocol_error);
    http::Response protocol = accept_response(kSampleKey, "chat").value();
    EXPECT_EQ(check_response(protocol, kSampleKey).error().code(), Errc::protocol_error);
    http::Response no_upgrade = good;
    no_upgrade.headers.remove("Upgrade");
    EXPECT_EQ(check_response(no_upgrade, kSampleKey).error().code(), Errc::protocol_error);
}

} // namespace
} // namespace degitx::ws
