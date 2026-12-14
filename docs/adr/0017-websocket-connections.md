# 0017. WebSocket connections: one reader drives control frames and keep-alive, sends wait for their write

Status: Accepted
Date: 2026-12-14

## Context
Stage 7b puts the frames and parser of ADR 0016 to work over a stream. dxdemon serves its
client application with:
- JSON requests and responses;
- pushes of new items to every subscribed client.

dxdemon's bus already gives each subscriber a bounded queue with an overflow policy
(coalesce, then resync). The connection must therefore:
- report a slow client as backpressure;
- not keep a queue of its own that hides one;
- let one encoded message be sent to many clients.

The client SDK connects to dxdemon over `ws://` or `wss://`.

Streams (`net::AnyStream` over TCP or TLS) allow one read and one write at a time, which may
run concurrently. Our structured concurrency (ADR 0007) has no detached tasks: a connection
cannot start a background writer or timer task of its own.

## Decision
1. **Reading is pull-based: `receive()` reads until the next whole data message, handling
   control frames on the way.**
   - **Pings.** A ping is answered with a pong.
   - **Close frames.** A close frame is answered (the code echoed), the output is shut down,
     and `receive()` returns `std::nullopt`, like the end of a `Channel`.
   - **One reader.** One `receive()` runs at a time: a second is a checked failure, like two
     reads on a socket. The connection must be read for control frames to be answered, which
     is the rule of Boost.Beast and most libraries without a background task. A server that
     only pushes still loops on `receive()`.
   - **Message size.** Messages are whole, within `max_message_size`. The application
     protocols in view (JSON RPC) need whole messages. Streaming large messages is left until
     a consumer needs it.
   - **Copies.** A message that arrived in one piece is returned as a view into the receive
     buffer, so there is no copy. Fragmented messages, or messages split across reads, are
     joined into one buffer. Views are valid until the next `receive()`.
   - **Cancellation.** Cancelling `receive()` while it waits for data loses nothing, even in
     the middle of a fragmented message: the joined part and the parser state stay.
2. **Keep-alive runs inside the reader.**
   - While `receive()` waits, silence for `ping_interval` (30 s) sends a ping. Silence for
     `ping_timeout` (30 s) after it fails the connection with `Errc::timed_out`.
   - Any received byte counts as a sign of life, so a busy connection never pings.
   - No timer runs while nobody reads, and an idle connection costs one timer.
3. **Sending writes whole frames under an async mutex and completes when written.**
   - **Backpressure.** Backpressure is the send itself: a peer that reads slowly makes sends
     wait. `write_timeout` (60 s) fails a peer that stops reading. Queues and overflow
     policies stay with the caller (dxdemon's bus), not hidden in the connection.
   - **Order.** Sends from many tasks go out one after another, whole, in FIFO order (the
     mutex is fair).
   - **Server frames** are written as two buffers, the header and the caller's payload,
     without copying.
   - **Client frames** are masked into a copy, 16 KiB at a time (the caller's data is const).
     Keys are drawn from `sys::secure_random` 64 at a time, one fresh key per frame.
   - **Control frames don't wait behind a send.**
     - If the lock is free, the reader writes its pong (or keep-alive ping) itself.
     - If a send holds the lock, the reader leaves the pong pending (only the latest ping's
       payload, as RFC 6455 §5.5.3 allows) and goes back to reading. The holder writes it
       right after its frame.
     - So a large send never blocks the reader, which would stall both peers if each waited
       on the other's full buffers.
4. **`PreparedMessage` is a server frame encoded once.**
   - `send(prepared)` writes its bytes as they are to each server connection: one encoding
     and one UTF-8 check per broadcast, not per client.
   - A client connection encodes it anew, since client frames need a fresh mask each.
5. **Closing is a handshake with a deadline.**
   - `close(code, reason)` sends the close frame, then waits up to `close_timeout` (5 s) for
     the peer's:
     - if a `receive()` is running, through it;
     - otherwise `close()` reads itself and drops data messages; a `receive()` started
       meanwhile waits for the end.
   - After the handshake the output is shut down (TCP FIN or TLS close_notify). The stream
     is closed when the connection is destroyed, since no operation may be running on it
     when it closes.
   - After `close()` starts, sends fail with `Errc::closed`.
6. **Failures are final and cancel the operations in progress.**
   - **Kinds of failure:**
     - a peer breaking the protocol: `receive()` fails with the parser's error after a close
       frame with its code (1002, 1007, 1009) was sent;
     - an end without a close frame: `Errc::protocol_error`;
     - stream errors;
     - write timeouts;
     - a cancelled write, which may have cut a frame.
   - **What a failure does.** It is recorded once, and every later operation returns it. A
     `StopSource` of the connection, passed as the extra stop token of `with_timeout` to
     every read and write, cancels whatever another task is doing.
   - **Lifetimes.** The state lives on the heap behind `Connection` (mutex, event and stop
     source cannot move), so `Connection` is movable and its operations keep a stable
     address.
7. **Opening is `ws::accept(exchange, options)` and `ws::connect(client, url, options)`.**
   - **accept** checks the request:
     - a bad request is answered with 400, another version with 426 naming version 13;
     - the subprotocol is the first of the server's list that the client offers;
     - it then upgrades through `http::Exchange`.
   - **connect** maps `ws` / `wss` to `http` / `https`:
     - it sends the handshake through `http::Client`, which provides TCP or TLS, timeouts
       and the TLS context, and does not follow redirects;
     - it checks the 101; another status is `Errc::permission_denied` with the status in the
       message;
     - it takes the connection with `ResponseStream::upgrade()`.

## Consequences
- **Costs** (MSVC release, 3.9 GHz x64), measured over in-memory streams, so they are the
  library's own work. A socket write costs microseconds more.

  | Operation | Result |
  |---|---|
  | A server send of a 100-byte text message, prepared (frame shared) | ~200 ns |
  | The same send, framed and UTF-8 checked per connection | ~220 ns |
  | A client send of 1 KiB, masked into a copy with a fresh key | ~250 ns, ~3.9 GiB/s |
  | A server receiving 100-byte text messages from masked frames | ~150 ns, ~6.6 M/s |

  - **Where send time goes.** Per message it goes to the chain of tasks: lock, timed write,
    `AnyStream`, stream. Framing a 100-byte message costs ~10 ns, so `PreparedMessage`
    matters little for the framing itself.
  - **What `PreparedMessage` is for.** Serializing a payload once (JSON for dxdemon) and
    sharing the bytes.
- **Tests:**
  - loopback TCP against another `Connection` and against a raw peer writing frames byte by
    byte;
  - the closing handshake from either side and with or without a running `receive()`;
  - protocol violations and their close codes; keep-alive; cancellation; close timeouts;
  - pongs during a large send; concurrent sends; prepared messages;
  - `accept` / `connect` through `http::Server` / `http::Client` (subprotocols, 400, 426,
    404 as `permission_denied`);
  - `wss` with one task sending megabyte messages while another receives.
- **Server shutdown.** `http::Server` cancels long-running handlers after `drain_timeout`
  when it stops, so WebSocket connections end without a close frame unless the application
  closes them (1001 "going away") when it stops. `http::Server::max_connections` counts
  WebSocket connections too.
- **Not in this step:**
  - streaming send or receive of a message in pieces;
  - user-initiated pings;
  - permessage-deflate;
  - the Autobahn suite in CI.
