# 0014. HTTP/1.1 server: one task per connection, streamed exchanges, the server owns framing

Status: Accepted
Date: 2026-12-14

## Context
Stage 6c-2 adds the network side of `degitx::http` on top of the parser of ADR 0013. It is split
in two steps:
- **6c-2a:** reading and writing messages over a connection, and the server.
- **6c-2b:** the client (connection pool, redirects, TLS, gzip, conditional requests).

This ADR covers 6c-2a. dxdemon serves a local REST API and, at stage 7, WebSocket; both need a
server that:
- handles many keep-alive connections on one event loop without a thread per connection;
- cannot be made to hold memory or connections by slow or malicious clients;
- gets framing right whatever the handler does, because a wrong `Content-Length` or a missing
  chunk terminator desynchronises the connection;
- hands a connection over to another protocol (101 Switching Protocols, CONNECT).

The server must work over TCP and TLS alike, and later the client pool must hold both kinds of
connection in one container.

## Decision
1. **`net::AnyStream` erases the stream type.**
   - One heap allocation per connection; each operation is one virtual call returning the
     wrapped stream's own task, so I/O costs nothing more.
   - Writing several buffers uses the stream's vectored write when it has one (TCP). Otherwise
     buffers of up to 16 KiB in all are joined into one write: one TLS record instead of
     several.
   - `shutdown()` maps to `shutdown()` (TLS close_notify) or `shutdown_write()` (TCP).
   - HTTP code is therefore not a template, lives in `.cpp` files, and serves TLS through a
     `StreamFactory` in `ServerOptions` (a TLS handshake, under `head_timeout`). `http` does
     not depend on `tls`.
2. **One task per connection; requests on it handled in order.**
   - `Server::run(listener)` accepts into a `TaskScope`. A `Semaphore` caps connections
     (`max_connections`); at the cap, accepting waits, so excess clients wait in the OS's
     listen queue instead of costing memory.
   - Transient accept errors (aborted connections) are skipped; running out of descriptors
     backs off for 100 ms.
   - Pipelined requests wait in the receive buffer until the previous exchange is done; the
     parser never reads ahead of the request being handled, so bytes after an upgrade request
     reach the new protocol untouched.
3. **The handler gets an `Exchange`, not a buffered request.**
   - The head is parsed before the handler runs; the body is read by the handler, as it
     arrives (`read_some`, views into the receive buffer) or whole (`read_body(max)`), so the
     handler decides how much memory a body may take.
   - `Expect: 100-continue` is answered when the handler first reads the body. A request
     refused without reading (401, 413) is then not uploaded for nothing.
   - The response is `respond(response, body)`, or `start_response`, `write`, `finish` for a
     body produced in pieces, or `upgrade(response)`, which returns the stream and the bytes
     already received after the request.
   - A handler error before a response becomes 500 (or 413/400/408 when a body read failed for
     that reason); after one, the connection closes.
4. **The server owns framing.**
   - `respond` sets `Content-Length`. A streamed body uses the handler's `Content-Length` if
     set (writes beyond it are refused, a short body closes the connection), else chunked for
     HTTP/1.1 and close-delimited for HTTP/1.0. `Transfer-Encoding` from the handler is
     dropped.
   - HEAD responses carry the `Content-Length` of the body given (or the handler's) but no
     body; 204 and 304 never carry a body, and 204 no `Content-Length`.
   - The server adds `Connection: close` whenever the connection will close, `Connection:
     keep-alive` for HTTP/1.0 clients that asked for it, and `Date` (formatted once per
     second).
5. **Keeping the connection is decided once, when the response head is written.**
   The connection stays open only if all hold: the client wants it, the server is not
   stopping, `max_requests_per_connection` is not reached, the body is not close-delimited,
   the handler did not ask to close, and the unread rest of the request body can be dropped:
   - fully read, or a `Content-Length` rest of at most `max_discard_size` (256 KiB);
   - a chunked body is tried and the connection closed if it turns out longer;
   - never when a 100-continue was not sent: the client may or may not send that body.
6. **Every wait has a deadline.**
   - `idle_timeout` (60 s): the first byte of a request; on expiry the connection closes
     silently.
   - `head_timeout` (30 s): from the first byte to the end of the head (slow-loris); on expiry
     408.
   - `io_timeout` (60 s): each body read and each response write.
   - The handler's own work is not limited: it may stream for as long as it writes.
7. **Malformed requests are answered, then the connection closed.** The parser now reports the
   status to answer (`RequestParser::error_status()`): 400, 413, 414 (request line too long),
   431 (head, fields or trailers), 501 (transfer coding), 505 (version).
8. **Closing after a response lingers.** The server ends its output, then reads and drops what
   the client still sends for up to 2 s (256 KiB), so the close does not reset the connection
   and destroy the response before the client has read it.
9. **Stopping drains.**
   - Cancelling `run()` stops accepting and stops waits for a next request through a second
     stop token: `with_timeout` / `with_deadline` gained overloads cancelled by an extra
     `StopToken`, so one wait can be cut short without cancelling its task.
   - Requests in progress finish, their responses with `Connection: close`.
   - After `drain_timeout` (10 s) the remaining handlers are cancelled. `run()` returns when
     every connection is closed.

## Consequences
- Throughput, MSVC release on a 3.9 GHz x64, client and server on one loop over loopback,
  the 13-field browser request answered with a 5-byte body:

  | Scenario | Result |
  |---|---|
  | One request at a time on a kept-alive connection | ~18.5 µs per round trip, ~54 k requests/s |
  | The same round trip without HTTP (`net` tcp_ping) | ~14.5 µs |
  | 16 pipelined requests at a time | ~8.3 µs per request, ~121 k requests/s |

  HTTP adds ~4 µs per request to the TCP round trip. With pipelining, each response is still
  one write system call; joining the responses to requests already received would save most
  of them. Browsers do not pipeline, so this is left until a consumer needs it.
- Each read and write with a deadline costs a coroutine frame and a timer. Measured within the
  numbers above; to revisit if per-request costs matter.
- No new fuzz target: every byte from the client goes through `RequestParser`, which has three.
  The server's own decisions (framing, keep-alive, discard) are covered by tests with a raw
  client that sends malformed and adversarial input.
- The handler runs inside the server's scope: a long-running upgraded connection (WebSocket)
  is cancelled with the rest when the drain timeout expires.
- Not in this step: the client (6c-2b), compressed responses (the handler can set
  `Content-Encoding` and compress itself), HTTP/2.
