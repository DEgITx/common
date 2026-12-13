# 0008. Networking: loop-bound sockets on Readiness, OS resolver on the pool, Happy Eyeballs

Status: Accepted
Date: 2026-12-13

## Context
Stage 5a builds `degitx::net` on the coroutine runtime of ADR 0007. `http`, `ws`, `tls`,
`mail` and the librats migration all depend on it, so its decisions fix their shape too.
ARCHITECTURE §6.5 already sets readiness-based I/O on every OS, no blocking calls on a loop
thread, cancellation and timeouts for every long operation, and no exceptions. The open
questions were:
- **What a socket object is.** Is it bound to a loop, or does each operation name one? Does it
  expose only tasks, or also calls that never wait (librats keeps its callback reactors for a
  while)?
- **How names are resolved.** Both reference implementations call `getaddrinfo` on the
  reactor thread and block it. Writing our own DNS client means parsing packets, handling
  `/etc/hosts`, search domains and per-OS configuration, and caching. PLAN open question 4.
- **How to connect to a name with several addresses.** A host whose IPv6 path is broken must
  not cost a full connect timeout before IPv4 is tried.
- **What differs between OSes.** The default of `IPV6_V6ONLY`, `SO_REUSEADDR` semantics,
  `SIGPIPE`, `WSAStartup`, and UDP "connection reset" reports on Windows.

## Decision
1. **A socket belongs to one event loop.**
   - `TcpSocket`, `TcpListener` and `UdpSocket` own an OS socket and an `async::Readiness` on
     the loop that created them: the task's loop for `connect`, the listener's loop for
     accepted sockets, and the given loop for `listen` and `bind`. They are used from that
     loop's thread only.
   - Operations are tasks (`read_some`, `write_all`, `accept`, `receive_from`, ...). They try
     the call first and wait for readiness only when it would block, so they are cancellable
     and `with_timeout` bounds them.
   - Every operation also has a `try_` form that never waits, for callback code and for
     protocol layers that drive their own waits.
   - "Would block" is `IoResult::would_block`, never an `Error`. The end of a stream is a read
     of 0 bytes. Failures are OS errors with their `Errc` category and context ("connecting to
     1.2.3.4:80").
   - Per-operation tasks allocate a coroutine frame. A 32-byte loopback ping-pong runs at
     68 k round trips/s against 72 k/s for the bare `Readiness` benchmark, so the cost is
     about 5%, and a custom awaiter is not worth its complexity yet.
2. **Names are resolved by the OS resolver on the `ThreadPool`.**
   - `resolve(pool, host)` calls `getaddrinfo` (`GetAddrInfoW` on Windows, for Unicode names)
     on a worker. It honours the system configuration (hosts file, search domains, mDNS,
     VPN resolvers), which a private DNS client would have to reimplement on every OS.
   - Numeric addresses never reach the resolver.
   - The OS call cannot be interrupted. A cancelled `resolve` therefore resumes at once with
     `Errc::cancelled` and abandons the lookup. The lookup's state is shared with the worker,
     which finishes the call and drops the result. A mutex guards the hand-over: a worker
     delivers (posts to the loop) only while the task still waits, and a posted delivery that
     arrives after an abandonment does nothing.
   - No `AI_ADDRCONFIG`: on hosts without a configured address it hides `localhost`, and
     `connect` copes with an unusable family by moving on.
   - The asynchronous `GetAddrInfoExW` is not used. It would only save a pool thread per
     concurrent lookup on Windows, and lookups are rare compared with connections.
   - This answers PLAN open question 4. A resolver of our own (or `GetAddrInfoExW`, or
     c-ares behind an ADR) can come later if a consumer needs thousands of concurrent lookups.
3. **Connecting by name uses Happy Eyeballs (RFC 8305).**
   - Addresses are tried in the resolver's (RFC 6724) order with the families interleaved,
     starting with the first address's family.
   - A new attempt starts when the previous one fails or after `attempt_delay` (default
     250 ms), and earlier attempts keep running. The first connection established wins, and the
     others are cancelled through a `TaskScope`.
   - If all attempts fail, the first error is reported. `getaddrinfo` returns both families
     at once, so the RFC's "Resolution Delay" does not apply.
4. **The same socket semantics on every OS.** Every socket is:
   - non-blocking;
   - not inherited by child processes (`SOCK_CLOEXEC` / `FD_CLOEXEC`, `WSA_FLAG_NO_HANDLE_INHERIT`);
   - unable to raise `SIGPIPE` (`MSG_NOSIGNAL`, `SO_NOSIGPIPE` on Apple).

   Beyond that:
   - IPv6 sockets set `IPV6_V6ONLY` explicitly. Dual stack is opt-in, because the default
     differs between OSes and Linux makes it configurable.
   - Listeners use `SO_REUSEADDR` on POSIX, so a restart is not refused while old connections
     sit in `TIME_WAIT`. On Windows they use `SO_EXCLUSIVEADDRUSE`, because Windows'
     `SO_REUSEADDR` would let another process steal the port.
   - UDP sockets on Windows turn off `SIO_UDP_CONNRESET`. Otherwise an ICMP "port unreachable"
     for an earlier datagram would fail the next receive.
   - `WSAStartup` runs once, on first use, and is never undone: sockets may live until the
     process exits.
5. **Addresses are values with a strict parser of our own.**
   - `IpAddress` is 16 bytes, a zone index and a family. It is constexpr-constructible,
     ordered and hashed.
   - Parsing follows RFC 4291 text forms, without the OS (a fuzz target checks it against
     glibc `inet_pton`).
   - Formatting follows RFC 5952.
   - Zones are numeric only. Interface names (`%eth0`) need an OS lookup, and `resolve`
     accepts them through `getaddrinfo`.
   - IPv4-mapped addresses stay distinct from IPv4, and `unmapped()` converts explicitly.
6. **The I/O buffers follow librats.**
   - `ReceiveBuffer` consumes in O(1), never zero-fills, and grows and shrinks by demand.
   - `SendBuffer` (librats' `ChainedSendBuffer`) packs small copies, takes over large
     strings, recycles one block, and is drained by vectored writes through
     `TcpSocket::write_all(SendBuffer&)`.
   - Neither zero-fills storage: librats zero-filled send chunks, a defect listed in PLAN
     appendix A.

## Consequences
- Protocol code is written once against the `Stream` concept (`read_some`, `write_all`).
  `tls::Stream` (5c) implements it over any `Stream`, and `http` and `ws` take any `Stream`.
- A socket cannot move between loops. A connection handed to another loop thread is closed
  and reopened, or its native handle is adopted there (`TcpSocket::adopt`).
- A lookup that hangs in the OS (an unreachable DNS server) occupies a pool worker until the
  OS gives up, even after the task has moved on. A pool sized for blocking work bounds the
  impact.
- On Windows a connection to a closed local port is refused only after about 2 s, because the
  OS retries the SYN after the RST. Happy Eyeballs and `with_timeout` hide this from
  consumers, but it slows the refused-connection tests there.
- Later work: multicast membership, batched UDP I/O (`recvmmsg` / `sendmmsg`, stage 13),
  socket options as consumers need them, and hardware-accelerated crypto in 5b.
