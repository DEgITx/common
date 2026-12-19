# 0024. UDP batches and multicast: runs the kernel may cut, one behaviour on every OS

Status: Accepted
Date: 2026-12-19

## Context
librats carries its peers over a UDP transport of its own and finds them with mDNS (PLAN 13e). Its
`core/udp_io` showed what the CPU time of such a transport goes to: the trip through the kernel,
once per datagram. Its mDNS sets socket options by hand, on one IPv4 interface. `UdpSocket` sent and
received one datagram per call and knew nothing of multicast.

Open were the shape of a batch, what happens when the kernel refuses part of one, and which
differences between OSes a socket should hide.

## Decision
1. **Batches are objects beside the socket.** A `UdpSendBatch` is filled by `add` (a copy) or by
   `prepare` / `commit` (written in place) and sent by `UdpSocket::try_send` or the task `send`. A
   `UdpReceiveBatch` is filled by `try_receive` / `receive` and read as a range of datagrams.
   - Whether the OS took one system call or many, and who cut and merged the datagrams, is not
     visible in the API. There is no second path for a platform without any of it (Apple).
2. **A send batch keeps its datagrams as runs**: one destination, equal sizes, the last possibly
   shorter. That is what `UDP_SEGMENT` and USO can cut, so a run is one message where they work, and
   one message per datagram where they do not.
3. **Offload is an option of the socket** (`UdpOptions::offload`), probed when it is bound, and
   `UdpSocket::offload()` tells what took effect. It is not the default because of the receiving
   side: a plain receive would get several datagrams glued together with no way to tell. Such a
   socket accepts only a `UdpReceiveBatch`; `receive_from` is a `DEGITX_CHECK`.
4. **The kernel's refusals are told apart.** Cutting can fail where single datagrams would go
   through, and dropping dozens of them at once would look like a broken path to a congestion
   control. So the same datagrams are sent again, singly:
   - the datagrams exceed the path's MTU (`EINVAL`, `EMSGSIZE`): this run only;
   - the device or the route cannot cut at all (`EIO`): segmentation is off for the socket from then
     on, because each failed attempt costs the copy of a whole run.

   An error about one destination drops the datagrams for it, and they are counted in
   `UdpSendResult::refused` with the first reason. The others are not affected.
5. **A full send buffer leaves the rest in the batch.** librats treats those datagrams as lost, and
   does so with `clear()`. Other code sends the batch again when the socket is writable.
6. **Multicast is per interface, by index**, for IPv4 and IPv6 alike (`MCAST_JOIN_GROUP`). The
   options apply to the socket's own family: a service on both families has two sockets. With
   `UdpOptions::packet_info` a datagram tells the address it was sent to and its interface.
7. **The same behaviour on every OS**, as ADR 0008 has it for the rest:
   - **`share_port` replaces `reuse_address`.** It says what it is for, and it works on Windows
     (where mDNS needs it, since the system holds port 5353) and on BSD systems (`SO_REUSEPORT`).
     Port 0 is never shared: with `SO_REUSEADDR` the kernel may pick a port that another sharing
     socket has.
   - Without it a port is exclusive, on Windows too (`SO_EXCLUSIVEADDRUSE`). There any process could
     take it otherwise.
   - A socket receives only the groups it joined. Linux gives a wildcard-bound socket every group
     that any socket of the host has joined, on every interface (`IP_MULTICAST_ALL`); leaving a group
     or choosing an interface would mean nothing. Found by a test on an Android phone.
   - Windows reports neither ICMP "port unreachable" nor "time exceeded" on a later receive.
8. **An IPv4 peer of a dual-stack socket has an IPv4 address**, for TCP too, where it was
   `::ffff:a.b.c.d`. The same peer then compares equal whichever socket saw it, and a UDP socket
   accepts IPv4 destinations and maps them itself. Addresses carry a zone only where they mean
   nothing without one (link-local, multicast). ADR 0008 decision 5 stands: `IpAddress` itself keeps
   mapped addresses distinct.

## Consequences
- 48 datagrams of 1200 bytes over loopback, sent and received, per datagram:

  | | Windows 11, MSVC x64 | Android 13, kernel 4.14, arm64 |
  |---|---|---|
  | one call each | 2.5 µs | 6.1 µs |
  | batch | 2.5 µs | 6.1 µs |
  | batch with `offload` | 0.15 µs | 2.8 µs |

  `sendmmsg` alone saves next to nothing: the way through the network stack costs, not the call. On
  Windows there is no such call at all.
- A datagram sent alone costs 3 to 8% more through a batch than through `try_send_to`.
- A receive batch on a merging socket reserves 64 KiB a buffer (2 MiB in all). The pages are touched
  only as far as traffic fills them.
- Segmented sends are safe on the vendor kernels that were in doubt: Linux 4.14 of an Android 13
  phone has a backport of `UDP_SEGMENT` that delivers every datagram. It loses them only with
  `SO_NO_CHECK`, which this library never sets, and its `UDP_GRO` merges nothing on loopback.
- The walk over a batch is a function apart from the socket (`detail::BatchSender`), so that a test
  can play a kernel that refuses: loopback never does.
- On Linux before 4.20 an IPv6 socket still hears the groups others joined (`IPV6_MULTICAST_ALL` does
  not exist there). `packet_info` tells such datagrams apart by their interface.
- Not here: choosing the source address of a send, ECN, and source-specific multicast. No consumer
  needs them yet.
