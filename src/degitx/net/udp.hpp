#pragma once

// UdpSocket: datagrams.
//
//   DEGITX_CO_TRY_ASSIGN(net::UdpSocket socket,
//                        net::UdpSocket::bind(loop, {net::IpAddress::any(net::IpFamily::v4), 0}));
//   DEGITX_CO_TRY(co_await socket.send_to(query, server));
//   std::array<std::byte, 1500> buffer;
//   DEGITX_CO_TRY_ASSIGN(net::Datagram datagram, co_await socket.receive_from(buffer));
//   // datagram.size bytes from datagram.from; datagram.truncated if it did not fit
//
// Like the TCP sockets: non-blocking, one loop, used from its thread; task operations are
// cancellable, try_ operations never wait. One task may receive while another sends. Callback
// code uses watch() and the try_ operations. Many datagrams at once: udp_batch.hpp.
//
// Every OS behaves the same: an ICMP report about an earlier datagram does not fail a later
// receive, nobody else can bind the port unless it is shared on purpose, and an IPv4 peer of a
// dual-stack socket has an IPv4 address.
//
// Multicast takes a socket per IP family and, to be heard on every network, the group joined on
// every interface (network_interfaces() in interfaces.hpp lists them):
//
//   const net::Address any{net::IpAddress::any(net::IpFamily::v4), 5353};
//   DEGITX_TRY_ASSIGN(net::UdpSocket socket,
//                     net::UdpSocket::bind(loop, any, {.share_port = true, .packet_info = true}));
//   DEGITX_TRY(socket.join_group(group, interface_index));

#include <degitx/async/event_loop.hpp>
#include <degitx/async/socket_handle.hpp>
#include <degitx/async/task.hpp>
#include <degitx/core/export.hpp>
#include <degitx/core/result.hpp>
#include <degitx/net/address.hpp>
#include <degitx/net/detail/owned_socket.hpp>
#include <degitx/net/io.hpp>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <utility>

namespace degitx::net {

class UdpReceiveBatch;
class UdpSendBatch;
struct UdpSendResult;

// A received datagram: `size` bytes at the front of the buffer, sent from `from`.
struct Datagram {
    std::size_t size = 0;
    Address from;
    // The datagram was larger than the buffer; its tail is lost.
    bool truncated = false;
    // With UdpOptions::packet_info: the address it was sent to (one of this host's, or a multicast
    // group) and the interface it came in on. Otherwise 0.0.0.0 and 0.
    IpAddress to;
    std::uint32_t interface_index = 0;
};

struct UdpOptions {
    // For an IPv6 address: also send and receive IPv4.
    bool dual_stack = false;
    // Allow sending to broadcast addresses (SO_BROADCAST).
    bool broadcast = false;
    // Let other sockets that ask for the same, of any process, have the port too (SO_REUSEADDR
    // and SO_REUSEPORT). Each gets every multicast datagram, as mDNS needs; a unicast one goes to
    // any one of them, so do not share a port that serves unicast. Ignored for port 0: the OS
    // could pick a port that is already shared.
    bool share_port = false;
    // Received datagrams say where they were sent to and which interface they came in on
    // (IP_PKTINFO, IPV6_RECVPKTINFO).
    bool packet_info = false;
    // Let the kernel cut up and merge runs of datagrams where it can, see udp_batch.hpp. Only a
    // batch can take merged datagrams apart, so such a socket receives into a UdpReceiveBatch.
    bool offload = false;
};

// What the running kernel does for a socket with UdpOptions::offload.
struct UdpOffload {
    // Cuts a buffer into datagrams (UDP_SEGMENT, USO). Turns false when a send shows that the
    // device or the route cannot do it.
    bool segmented_send = false;
    // Merges datagrams of one sender (UDP_GRO, URO).
    bool merged_receive = false;
};

class UdpSocket {
public:
    // Not open.
    UdpSocket() noexcept = default;

    // Binds `address` (port 0: any free port, see local_address()); waits run on `loop`.
    [[nodiscard]] DEGITX_API static Result<UdpSocket>
    bind(async::EventLoop& loop, const Address& address, const UdpOptions& options = {});

    // Sends one datagram, waiting if the send buffer is full. A datagram is sent whole or not
    // at all; a too large one is an OS error.
    [[nodiscard]] DEGITX_API async::Task<Status> send_to(ConstBuffer data, Address to);
    [[nodiscard]] DEGITX_API Result<IoResult> try_send_to(ConstBuffer data, const Address& to);

    // Receives one datagram, waiting for it. DEGITX_CHECK, here and in try_receive_from: the
    // socket does not merge datagrams (UdpOptions::offload).
    [[nodiscard]] DEGITX_API async::Task<Result<Datagram>> receive_from(MutableBuffer buffer);
    // A pending datagram, nullopt if there is none.
    [[nodiscard]] DEGITX_API Result<std::optional<Datagram>> try_receive_from(MutableBuffer buffer);

    // Sends the datagrams of `batch` in order, as many as the send buffer takes now. Those it did
    // not take stay in the batch (UdpSendResult::would_block); all others leave it.
    [[nodiscard]] DEGITX_API UdpSendResult try_send(UdpSendBatch& batch);
    // The same, waiting for room until the batch is empty.
    [[nodiscard]] DEGITX_API async::Task<Result<UdpSendResult>> send(UdpSendBatch& batch);

    // Replaces the contents of `batch` with pending datagrams; false if there are none. More can
    // be pending than a batch takes at once, so repeat it until it says false.
    [[nodiscard]] DEGITX_API Result<bool> try_receive(UdpReceiveBatch& batch);
    // The same, waiting for at least one datagram.
    [[nodiscard]] DEGITX_API async::Task<Status> receive(UdpReceiveBatch& batch);

    // What the kernel does with batches on this socket.
    [[nodiscard]] UdpOffload offload() const noexcept { return offload_; }

    // Receives what is sent to a multicast group on one interface, or ends that. With interface 0
    // the OS picks one. Closing the socket leaves its groups. Errc::invalid_argument if `group` is
    // not a multicast address of the socket's family.
    [[nodiscard]] DEGITX_API Status join_group(const IpAddress& group,
                                               std::uint32_t interface_index = 0);
    [[nodiscard]] DEGITX_API Status leave_group(const IpAddress& group,
                                                std::uint32_t interface_index = 0);
    // The interface that multicast goes out on. 0, the default: the OS picks one.
    [[nodiscard]] DEGITX_API Status set_multicast_interface(std::uint32_t interface_index);
    // How many networks multicast may cross. 1, the default, stays on the local one.
    [[nodiscard]] DEGITX_API Status set_multicast_hops(int hops);
    // Whether multicast also reaches the sockets of the host it is sent from, as it does by
    // default. Windows asks the receiving socket, every other OS the sending one: set it on both.
    [[nodiscard]] DEGITX_API Status set_multicast_loopback(bool on);

    // Callbacks instead of tasks: see TcpSocket::watch.
    [[nodiscard]] Status watch(async::Interest interest, async::EventLoop::IoCallback callback) {
        return socket_.watch(interest, std::move(callback));
    }
    [[nodiscard]] Status set_interest(async::Interest interest) {
        return socket_.set_interest(interest);
    }
    void unwatch() noexcept { socket_.unwatch(); }

    [[nodiscard]] DEGITX_API Result<Address> local_address() const;
    [[nodiscard]] DEGITX_API Status set_receive_buffer_size(int bytes);
    [[nodiscard]] DEGITX_API Status set_send_buffer_size(int bytes);

    [[nodiscard]] bool is_open() const noexcept { return socket_.is_open(); }
    [[nodiscard]] async::SocketHandle native_handle() const noexcept { return socket_.get(); }
    [[nodiscard]] async::EventLoop* loop() const noexcept { return socket_.loop(); }
    void close() noexcept { socket_.close(); }

private:
    UdpSocket(detail::OwnedSocket socket, IpFamily family, bool packet_info) noexcept
        : socket_(std::move(socket)), family_(family), packet_info_(packet_info) {}

    [[nodiscard]] DEGITX_API Status check_group(const IpAddress& group) const;

    detail::OwnedSocket socket_;
    IpFamily family_ = IpFamily::v4;
    bool packet_info_ = false;
    UdpOffload offload_;
};

} // namespace degitx::net
