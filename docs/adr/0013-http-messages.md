# 0013. HTTP/1.1 messages: one strict incremental parser, the head copied once

Status: Accepted
Date: 2026-12-14

## Context
Stage 6c adds `degitx::http`. It is split in two steps:
- **6c-1:** messages, an incremental HTTP/1.1 parser for requests and responses, and writing
  messages. No I/O.
- **6c-2:** the client and the server on top of `net`, `tls`, `url` and `compress`.

This ADR covers 6c-1. The parser reads untrusted input on both sides:
- dxdemon's server reads requests from its clients;
- the client reads responses from arbitrary web servers.

dx's `net/http` was a client with ad hoc parsing. PLAN appendix A lists its defects:
- no CR/LF validation of headers it sent (header injection);
- a fixed 1 KiB head buffer that aborted the process;
- an unchecked chunk CRLF;
- an unchecked status line length.

Two parsers that disagree about where a message ends let a request be smuggled past one of
them. Leniency therefore costs security, not only correctness.

## Decision
1. **One state machine, two facades.**
   - `RequestParser` and `ResponseParser` wrap `detail::ParserCore`.
   - `parse(input)` takes any piece of input and reports one event:
     - `head`;
     - `body`: a view into the input, never copied;
     - `complete`;
     - `need_more`: everything was consumed.
   - `finish()` reports the peer's close: it completes a close-delimited body, or reports a
     message cut short with `Errc::protocol_error`.
   - How the input is split never changes the events. The tests and the fuzz targets check
     this for every split.
2. **The head is copied once.**
   - It is accumulated into a string as it arrives, scanning only the new bytes for line ends.
   - When the head is complete, that string becomes the `Headers` storage: fields are 32-bit
     offsets into it.
   - A parsed head costs about two allocations. The caller need not keep the head in its
     receive buffer, and no event points into a buffer that has gone.
3. **Strict RFC 9112 framing.**
   - Lines end in CRLF.
   - Field names are tokens, with no whitespace before the colon. Values have no controls;
     obs-text is allowed.
   - obs-fold is rejected in requests and replaced by spaces in responses, as the RFC asks of
     user agents.
   - `Transfer-Encoding` may only be `chunked`, once, as the last coding. Other codings are
     `Errc::unsupported`: the server answers 501, and the client cannot decode them.
   - A request with both `Transfer-Encoding` and `Content-Length`, or with `Transfer-Encoding`
     in HTTP/1.0, is rejected.
   - A response with either is read by its `Transfer-Encoding`, and the connection is not
     reused.
   - `Content-Length` is digits only. It may repeat only with the same value.
   - Chunk sizes, chunk extensions (grammar checked, values ignored), the CRLF after each
     chunk and the trailer fields are validated.
   - Responses to HEAD, and 1xx, 204 and 304 responses, have no body.
   - After a 101, or a 2xx response to CONNECT, the parser stops: the rest belongs to the
     next protocol (the `ws` upgrade hook).
   - Requests need exactly one `Host` in HTTP/1.1.
   - The target has the form its method needs: origin-form, absolute-form, authority-form for
     CONNECT, or `*` for OPTIONS. It contains only RFC 3986 characters, with complete `%`
     escapes.
   - HTTP/1.x only. A higher minor version counts as 1.1.
   - Two leniencies that cannot affect framing:
     - empty lines before a request line (RFC 9112 §2.2);
     - a status line without the space before an empty reason.
4. **Limits are explicit (`ParserLimits`):**

   | Limit | Default |
   |---|---|
   | Head size | 64 KiB |
   | Header count | 128 |
   | Body size | 64 MiB |
   | Trailer size | 16 KiB |
   | Chunk size line | 4 KiB |

   - A `Content-Length` above the body limit is refused at the head.
   - Errors map to the status a server answers with:

     | Error | Status |
     |---|---|
     | `parse_error` | 400 |
     | `limit_exceeded` | 413 / 414 / 431 |
     | `unsupported` | 501 / 505 |

   - After an error, the parser returns `Errc::invalid_state` until `reset()`.
5. **Writing refuses injection.**
   - `Headers::add()` / `set()` accept only tokens and field values.
   - `append_head()` checks:
     - the method is a token;
     - the target has the parser's character set;
     - the reason has no controls;
     - the status is in 100..599.
   - What can be written parses back to the same message; the fuzz targets check this.
   - Framing fields stay the caller's. The client (6c-2) will always send `Content-Length`
     for a body, fixing dx's empty-POST defect.
6. **Messages are plain values.**
   - `Request{method, target, version, headers}` and
     `Response{status, reason, version, headers}`.
   - `Headers` keeps fields in order with their names as written, compares names ignoring
     case, and answers `get`, `count` and `has_token` (comma lists such as `Connection`).

## Consequences
- Throughput, MSVC release on a 3.9 GHz x64:

  | Operation | Result |
  |---|---|
  | Parse a 13-field browser request (~700 bytes, head only) | ~0.85 µs, ~790 MiB/s, ~1.2 M requests/s |
  | The same request in 64-byte pieces | ~1.0 µs |
  | A response with a 64 KiB `Content-Length` body | ~0.26 µs (the body is not copied) |
  | The same body in 4 KiB chunks | ~0.67 µs |
  | Write that request's head | ~0.15 µs |

- Reserving the head's text once (sized by the end of the head when it is all in the input)
  and the field array by the line count gave ~10% over growing them.
- Fuzz targets: `http_request`, `http_response` and `http_chunked`. Each checks:
  - split consistency;
  - the body limit;
  - write → parse round trips (re-encoding the body, for chunked).
- Some messages that lenient implementations accept are refused:
  - raw `|`, `{` or spaces in targets;
  - bare LF line ends;
  - obs-fold in requests.

  A server answers 400; a client reports the error. Relaxing any of these needs a new
  decision.
- Not in this step: the client, the server, gzip/deflate bodies, and conditional request
  helpers (6c-2). HTTP/2 is out of scope.
