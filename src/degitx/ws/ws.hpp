#pragma once

// degitx::ws: WebSocket (RFC 6455): frames, an incremental frame parser, the opening handshake
// and connections. See docs/adr/0016-websocket-frames.md and 0017-websocket-connections.md.

#include <degitx/ws/connection.hpp>
#include <degitx/ws/frame.hpp>
#include <degitx/ws/handshake.hpp>
#include <degitx/ws/parser.hpp>
