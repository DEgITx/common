#pragma once

// Upgraded: a connection that left HTTP (101 Switching Protocols, or a tunnel after CONNECT),
// handed to the code that speaks the new protocol on it — on the server by Exchange::upgrade(),
// on the client by ResponseStream::upgrade().

#include <degitx/net/any_stream.hpp>

#include <string>

namespace degitx::http {

struct Upgraded {
    net::AnyStream stream;
    // What the peer sent after the HTTP message, which belongs to the new protocol.
    std::string buffered = {}; // NOLINT(readability-redundant-member-init)
};

} // namespace degitx::http
