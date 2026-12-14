# 0016. WebSocket frames: an incremental parser that unmasks in place and checks text as it arrives

Status: Accepted
Date: 2026-12-14

## Context
Stage 7 adds `degitx::ws` (RFC 6455) on top of the HTTP upgrade hooks of ADR 0014 and 0015.
dxdemon pushes items to its client application over WebSocket. The same message often goes to
every connected client, and the client application may also run against servers dxdemon does
not control.

Like HTTP, the stage is split in two:
- **7a:** frames, the frame parser and the opening handshake, without I/O;
- **7b:** `ws::Connection` over a stream: reading messages, sending with backpressure,
  ping/pong keep-alive, the closing handshake, broadcast.

This ADR covers 7a.

Frames arrive split anywhere by TCP. A peer can send:
- huge length fields;
- fragments without end;
- invalid UTF-8;
- control frames between the fragments of a message.

The parser must hold no more memory than the caller allows, and must fail with the close code
RFC 6455 prescribes.

## Decision
1. **One incremental `ws::Parser` per direction, reporting events, like `http`'s parsers.**
   - **Events.** `parse(input)` returns `need_more`, `data` (a piece of a message, with
     `first` / `last`), `ping`, `pong` or `close`, and how many bytes it consumed.
   - **Role.** The parser is built for a role: a server reads masked frames, a client unmasked
     ones; the other kind is a protocol error.
   - **Copies.** Data payloads are not copied. The input is taken mutable, unmasked in place,
     and pieces are views into it. Control payloads (at most 125 bytes) are collected in the
     parser, since they must be whole before they mean anything.
   - **Assembly.** Messages are not assembled by the parser: 7b decides whether a message is
     buffered or streamed.
2. **Every rule of RFC 6455 §5 is checked, and each failure names its close code**
   (`error_close_code()`, like `http::RequestParser::error_status()`):
   - **1002, protocol error:**
     - RSV bits set (no extension is negotiated);
     - unknown opcodes;
     - masking that does not fit the role;
     - lengths not in their shortest form or with the top bit set;
     - fragmented or oversized control frames;
     - continuations outside a message, a new message inside one;
     - close payloads of one byte or with a code that may not be sent.
   - **1009, message too big:** a message over `max_message_size` (16 MiB by default). It is
     checked from each frame header, before the payload arrives, so a claimed length costs
     nothing.
   - **1007, invalid payload data:** invalid UTF-8 in text messages and close reasons.
   - After an error or a close frame the parser refuses input until `reset()`.
3. **Text is validated as it arrives, with a new `core` piece: `Utf8Validator`.**
   - It takes text in pieces split anywhere and fails at the first byte that makes it invalid.
     It keeps only the 1–3 bytes of a code point cut by a split.
   - A bad message is therefore refused before its end arrives, even when it is fragmented,
     which is what RFC 6455 §8.1 asks for and the Autobahn suite tests.
   - Validation uses `utf8_valid_prefix`, which checks ASCII eight bytes at a time.
4. **Writing is free functions over caller buffers.**
   - `write_header` writes into a 14-byte array; `append_frame` and `append_close` append to a
     `std::string`.
   - `apply_mask` masks a word at a time from any offset, so a payload can be masked in
     pieces.
   - Server frames are unmasked, so a message for many clients is encoded once and the same
     bytes are sent to all (7b's broadcast).
   - Masking keys are the caller's. 7b draws them from `sys::secure_random`, as RFC 6455
     §5.3 asks for unpredictable keys.
5. **The opening handshake is checking and building fields, not I/O.**
   - The server side:
     - `check_request` checks method, version, `Upgrade`, `Connection`, a 16-byte base64
       key, and version 13; another version is `Errc::unsupported`, to answer 426;
     - `accept_response` builds the 101.
   - The client side: `add_request_fields`, then `check_response` checks the accept value,
     and that the subprotocol chosen is one offered and no extension is chosen.
   - The exchange itself is `http::Server` / `http::Client`'s.
   - No extension is negotiated, permessage-deflate included (deferred, as PLAN says).
6. **`ws` depends on `http` (public: the handshake takes `http::Request` / `Response`), and on
   `crypto` (SHA-1) and `sys` (random) privately.**

## Consequences
- Costs, MSVC release on a 3.9 GHz x64:

  | Operation | Result |
  |---|---|
  | `append_frame` of a 100-byte text message | ~9.7 ns |
  | `apply_mask` | ~34 GiB/s |
  | A server parsing a masked 64 KiB frame (unmasking in place) | ~32 GiB/s |
  | A client parsing 100-byte text messages, UTF-8 checked | ~25 M messages/s, 2.4 GiB/s |

- Fuzz target `ws_frame`:
  - input fed whole and in pieces gives the same messages, control frames and error;
  - every error carries its close code;
  - completed text messages are UTF-8;
  - what was parsed, written again as fragmented frames, parses back the same.

  The `utf8` target now also checks that `Utf8Validator`, fed in pieces, fails exactly where
  the text stops being a prefix of valid UTF-8.
- Unmasking in place means the parser writes to the receive buffer: the caller must not keep
  views of it from before the parse.
- Not in this step: the connection (7b), permessage-deflate, the Autobahn suite in CI.
