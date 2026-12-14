# 0015. HTTP/1.1 client: a per-origin pool, streamed responses, redirects and decompression built in

Status: Accepted
Date: 2026-12-14

## Context
Stage 6c-2b completes `degitx::http` with the client; the server is ADR 0014. The client's
first consumer is dxdemon:
- RSS/Atom feeds polled with conditional requests;
- JSON APIs (GET and POST, authorization headers);
- LLM HTTP APIs, whose responses can stream for minutes.

Later consumers are the WebSocket client (stage 7, needs an upgrade) and librats.

These requests go to servers on the open internet, so the client has to cope with what servers
there do:
- they close idle connections without warning;
- they redirect across hosts and schemes;
- they compress;
- they announce lengths they do not send;
- they answer with bodies of any size.

The reference client (dx `net/http`) has no keep-alive, no redirects and no compression, and
resolves names blocking.

## Decision
1. **`Client` keeps a pool of connections per origin.**
   - **Origin and limit.** The pool key is scheme, lower-cased host and port.
     `max_connections_per_origin` (6, as browsers) bounds the connections to one origin, in
     use and idle together.
   - **Permits.** A request takes a permit from the origin's `Semaphore` before it takes a
     connection. It then reuses the most recently used idle one, or connects. A new connection
     is made only when none is idle, so in use plus idle never exceeds the limit.
   - **Waiting.** Requests over the limit wait, FIFO and cancellable.
   - **Removing origins.** An origin's entry goes away when it has no connection and no waiter,
     so a crawler visiting many hosts does not accumulate them.
   - **Return to the pool.** A connection returns to the pool the moment its response body
     ends, and only when all of these hold:
     - the server keeps it;
     - nothing follows the response in the receive buffer;
     - the client still exists.
   - **Expiry.**
     - An idle connection expires after `idle_timeout` (30 s), or 1 s before the server's
       `Keep-Alive: timeout`.
     - Expired connections are closed when the client is next used (a sweep at most once a
       second) or by `close_idle()`.
     - No background task or timer runs between requests, so an idle client costs nothing.
2. **A stale connection is retried once, for idempotent requests only.**
   - A server may close an idle connection just as the client reuses it. A request then fails
     with an end of stream or a reset before any response byte.
   - It is sent again once on a new connection if its method is idempotent (GET, HEAD,
     OPTIONS, TRACE, PUT, DELETE) or it carries an `Idempotency-Key`.
   - A POST is not retried: the server may have acted on it. The error goes to the caller.
   - Probing an idle connection before use would need a read on it, which `Stream` does not
     offer without waiting; the retry covers the same case at no cost when connections are
     fine.
3. **`open()` returns the response head; the body is read from a `ResponseStream`.**
   - `read_some()` returns views into the receive buffer, or into the decompression buffer.
     The caller decides how much memory a body may take; an LLM stream is processed as it
     arrives.
   - `fetch()` / `get()` read the whole body, at most `limits.max_body_size`.
   - Interim 1xx responses are skipped.
   - Destroying a stream before its body ends closes the connection: draining an unknown rest
     could take longer than a new connection.
   - A `ResponseStream` may outlive the `Client`. The client's state is shared; streams hold a
     weak reference and close their connection if the client is gone. Request tasks hold a
     strong one from their creation.
4. **The client owns framing and the fields that depend on it.**
   - It writes these fields:
     - `Host` from the URL;
     - `Content-Length` for a body, and `0` for POST, PUT and PATCH without one;
     - `User-Agent` and `Accept-Encoding` unless the request has them.
   - A `Transfer-Encoding` in the request is refused, and a `Content-Length` or `Host` there
     is replaced.
   - Request bodies are a `std::string`. Streaming uploads have no consumer yet: an
     `open_upload()` with a body writer can be added beside `open()`.
5. **Redirects are followed as browsers do, with credentials kept to their origin.**
   - **Which.** 301, 302, 303, 307 and 308 with a `Location` are followed, up to
     `max_redirects` (10). The `Location` is resolved against the current URL (RFC 3986).
   - **Method.** 303 turns the method into GET (HEAD stays), and so do 301 and 302 for POST.
     The body and `Content-Type` / `-Encoding` / `-Language` / `-Location` are then dropped.
   - **Connection.** The redirect's body is read and dropped up to 64 KiB, so the connection
     returns to the pool.
   - **Credentials.** Crossing to another origin drops `Authorization`, `Cookie` and
     `Proxy-Authorization`.
   - **Limits.** Past the limit, the last redirect response is returned: the caller sees a 3xx
     and decides. A redirect to a scheme other than http or https is `Errc::unsupported`.
6. **Decompression only of what the client asked for.**
   - With `decompress` (and the `compress` component), the client sends
     `Accept-Encoding: gzip, deflate`.
   - **Decoding.** A response with exactly one coding it knows (`gzip`, `x-gzip`, `deflate`)
     is inflated while it is read. `deflate` is detected as zlib or raw, since servers send
     both.
   - **Fields.** `Content-Encoding` and `Content-Length` are then removed from the response,
     and `decompressed()` says so.
   - **Limit.** The decompressed body has the same `max_body_size` limit, enforced by
     `Inflater`'s output limit, so a decompression bomb costs at most the limit.
   - **Caller's own coding.** A request with its own `Accept-Encoding` gets the body as sent.
7. **Timeouts per phase; the whole request is the caller's.**
   - `connect_timeout` (30 s) covers resolution, Happy Eyeballs and the TLS handshake.
   - `io_timeout` (60 s) covers each write and each wait for response data, the first byte
     included.
   - A total deadline is `async::with_timeout` around the call. Cancellation closes the
     connection, whose state is then unknown.
8. **TLS and compression are optional dependencies of `http`.**
   - With the `tls` component, https URLs connect through `tls::Stream` with SNI and
     hostname checks, verified against `ClientOptions::tls`. Without it, against a context
     with the system's roots, created on the `ThreadPool` (loading the roots blocks) once per
     client. Without `tls`, https is `Errc::unsupported`, as ARCHITECTURE §5 states.
   - `http` links `tls` publicly when it exists, because `ClientOptions` holds a
     `tls::Context`; the field exists only when `DEGITX_HAS_TLS`. The server keeps using its
     `StreamFactory`. This revises ADR 0014's "`http` does not depend on `tls`": the server
     part still does not.
   - `compress` is a private dependency.
9. **Conditional requests are two small helpers, not a cache.**
   - `Validators::from(headers)` keeps `ETag` and `Last-Modified`.
   - `Validators::apply(headers)` sets `If-None-Match` and `If-Modified-Since`.
   - A 304 answer means the copy is current. Storing copies is the consumer's business (dxdemon
     keeps feed state in its own store).
10. **Upgrades are handed over.** After 101 (or 2xx to CONNECT), `ResponseStream::upgrade()`
    returns the stream and the bytes after the response (`Upgraded`, now shared with the server
    in `upgraded.hpp`). The connection leaves the pool. This is the hook for the WebSocket
    client.

## Consequences
- Cost: MSVC release on a 3.9 GHz x64, client and server on one loop over loopback, the server
  answering with a 5-byte body:

  | Scenario | Result |
  |---|---|
  | `Client::fetch()`, one request at a time on a pooled connection | ~21.6 µs, ~46 k requests/s |
  | The same server with a raw client and a prepared request (ADR 0014) | ~18.9 µs |

  The client adds ~2.7 µs per request: the origin key, the head written from the request's
  fields, an exchange object and the coroutine frames of the request. Small next to any real
  network round trip; to revisit if a consumer issues requests at loopback rates.
- No new fuzz target: every byte from the server goes through `ResponseParser` (fuzzed) and
  `Inflater` (fuzzed). The client's own decisions are covered by tests against `http::Server`
  and against a scripted raw server that misbehaves:
  - 1xx responses;
  - close-delimited and truncated bodies;
  - no response at all;
  - malformed heads;
  - connections closed while pooled.
- `ClientOptions` differs between builds with and without TLS: code that sets
  `ClientOptions::tls` must check `DEGITX_HAS_TLS`.
- An idle connection the server closed stays open on the client (CLOSE_WAIT) until the client
  is next used, `close_idle()` is called, or the client is destroyed: at most
  `max_connections_per_origin` sockets per origin. A consumer that goes quiet for long should
  call `close_idle()`.
- Not in this step:
  - proxies (`CONNECT` tunnels and absolute-form requests);
  - cookies;
  - streaming uploads and `Expect: 100-continue`;
  - Brotli and zstd;
  - HTTP/2.
