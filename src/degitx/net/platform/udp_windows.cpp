// Datagram calls of Winsock.

#include <degitx/net/platform/native.hpp>
#include <degitx/net/platform/socket_api.hpp>

#include <mswsock.h>

#include <algorithm>
#include <array>
#include <climits>
#include <cstdint>
#include <cstring>

// Not declared by every SDK; the values are fixed by the Winsock ABI.
#ifndef UDP_SEND_MSG_SIZE
#define UDP_SEND_MSG_SIZE 2 // USO: Windows 10 2004, Server 2022
#endif
#ifndef UDP_RECV_MAX_COALESCED_SIZE
#define UDP_RECV_MAX_COALESCED_SIZE 3 // URO: Windows 11, Server 2022
#endif
#ifndef UDP_COALESCED_INFO
#define UDP_COALESCED_INFO 3
#endif
#ifndef MCAST_LEAVE_GROUP
#define MCAST_LEAVE_GROUP 42
#endif

namespace degitx::net::detail {
namespace {

template <class T>
[[nodiscard]] Status set_native(SocketHandle socket, int level, int name, const T& value,
                                const char* what) {
    if (::setsockopt(native(socket), level, name, reinterpret_cast<const char*>(&value),
                     sizeof(value)) != 0) {
        return socket_error(last_error(), what);
    }
    return {};
}

// WSARecvMsg has no import; the provider hands out a pointer to it. Every socket here is of the
// same provider, the system's. nullptr if it has none.
[[nodiscard]] LPFN_WSARECVMSG receive_message_function(SocketHandle socket) {
    static const auto kFunction = [socket] {
        LPFN_WSARECVMSG function = nullptr;
        GUID id = WSAID_WSARECVMSG;
        DWORD returned = 0;
        if (::WSAIoctl(native(socket), SIO_GET_EXTENSION_FUNCTION_POINTER, &id, sizeof(id),
                       static_cast<void*>(&function), sizeof(function), &returned, nullptr,
                       nullptr) != 0) {
            function = nullptr;
        }
        return function;
    }();
    return kFunction;
}

[[nodiscard]] WSABUF to_native_buffer(std::span<const std::byte> bytes) noexcept {
    WSABUF buffer{};
    buffer.len = static_cast<ULONG>(std::min<std::size_t>(bytes.size(), INT_MAX));
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
    buffer.buf = reinterpret_cast<CHAR*>(const_cast<std::byte*>(bytes.data()));
    return buffer;
}

template <class T>
[[nodiscard]] T read_control(WSACMSGHDR* header) noexcept {
    T value{};
    std::memcpy(&value, WSA_CMSG_DATA(header), sizeof(value));
    return value;
}

// Everything a received message can bring beside its data.
constexpr std::size_t kControlSize = WSA_CMSG_SPACE(sizeof(in6_pktinfo)) +
                                     WSA_CMSG_SPACE(sizeof(in_pktinfo)) +
                                     WSA_CMSG_SPACE(sizeof(DWORD));

void read_details(WSAMSG& message, ReceiveSlot& slot) noexcept {
    Datagram& datagram = slot.datagram;
    for (WSACMSGHDR* header = WSA_CMSG_FIRSTHDR(&message); header != nullptr;
         header = WSA_CMSG_NXTHDR(&message, header)) {
        if (header->cmsg_level == IPPROTO_IP && header->cmsg_type == IP_PKTINFO) {
            const auto info = read_control<in_pktinfo>(header);
            std::array<std::uint8_t, 4> bytes{};
            std::memcpy(bytes.data(), &info.ipi_addr, bytes.size());
            datagram.to = IpAddress::v4(bytes[0], bytes[1], bytes[2], bytes[3]);
            datagram.interface_index = static_cast<std::uint32_t>(info.ipi_ifindex);
        } else if (header->cmsg_level == IPPROTO_IPV6 && header->cmsg_type == IPV6_PKTINFO) {
            const auto info = read_control<in6_pktinfo>(header);
            std::array<std::uint8_t, 16> bytes{};
            std::memcpy(bytes.data(), &info.ipi6_addr, bytes.size());
            datagram.interface_index = static_cast<std::uint32_t>(info.ipi6_ifindex);
            datagram.to = from_native_v6(bytes, datagram.interface_index);
        } else if (header->cmsg_level == IPPROTO_UDP && header->cmsg_type == UDP_COALESCED_INFO) {
            const auto segment = read_control<DWORD>(header);
            if (segment > 0 && segment < datagram.size) {
                slot.segment = segment;
            }
        }
    }
}

// Receives into `slot`; 0 or the Winsock error.
[[nodiscard]] int receive_one(SocketHandle socket, ReceiveSlot& slot, bool details) {
    SockAddr from;
    from.length = sizeof(from.storage);
    WSABUF buffer = to_native_buffer(slot.buffer);
    DWORD size = 0;
    int error = 0;
    alignas(WSACMSGHDR) std::array<char, kControlSize> control{};
    WSAMSG message{};
    if (details) {
        message.name = from.get();
        message.namelen = from.length;
        message.lpBuffers = &buffer;
        message.dwBufferCount = 1;
        message.Control.len = static_cast<ULONG>(control.size());
        message.Control.buf = control.data();
        if (receive_message_function(socket)(native(socket), &message, &size, nullptr, nullptr) !=
            0) {
            error = last_error();
        }
        from.length = message.namelen;
    } else {
        DWORD flags = 0;
        if (::WSARecvFrom(native(socket), &buffer, 1, &size, &flags, from.get(), &from.length,
                          nullptr, nullptr) != 0) {
            error = last_error();
        }
    }
    if (error != 0 && error != WSAEMSGSIZE) {
        return error;
    }
    slot.datagram = {};
    // WSAEMSGSIZE: the buffer is full of the datagram's front, and the rest is lost.
    slot.datagram.size = error == 0 ? size : buffer.len;
    slot.datagram.truncated = error != 0 || (message.dwFlags & MSG_TRUNC) != 0;
    slot.datagram.from =
        from_sockaddr(from.get(), static_cast<std::size_t>(from.length)).value_or(Address{});
    slot.segment = slot.datagram.size;
    if (details) {
        read_details(message, slot);
    }
    return 0;
}

// Sends one datagram, or several that the stack is to cut apart; 0 or the Winsock error.
[[nodiscard]] int send_one(SocketHandle socket, SockAddr& to, const OutgoingMessage& message) {
    WSABUF buffer = to_native_buffer(message.data);
    DWORD sent = 0;
    if (message.segment == 0) {
        return ::WSASendTo(native(socket), &buffer, 1, &sent, 0, to.get(), to.length, nullptr,
                           nullptr) == 0
                   ? 0
                   : last_error();
    }
    alignas(WSACMSGHDR) std::array<char, WSA_CMSG_SPACE(sizeof(DWORD))> control{};
    WSAMSG segments{};
    segments.name = to.get();
    segments.namelen = to.length;
    segments.lpBuffers = &buffer;
    segments.dwBufferCount = 1;
    segments.Control.len = static_cast<ULONG>(control.size());
    segments.Control.buf = control.data();
    WSACMSGHDR* const header = WSA_CMSG_FIRSTHDR(&segments);
    header->cmsg_level = IPPROTO_UDP;
    header->cmsg_type = UDP_SEND_MSG_SIZE;
    header->cmsg_len = WSA_CMSG_LEN(sizeof(DWORD));
    const DWORD size = message.segment;
    std::memcpy(WSA_CMSG_DATA(header), &size, sizeof(size));
    return ::WSASendMsg(native(socket), &segments, 0, &sent, nullptr, nullptr) == 0 ? 0
                                                                                    : last_error();
}

[[nodiscard]] SendFailure classify(int error, bool segments) noexcept {
    switch (error) {
    case 0:
        return SendFailure::none;
    case WSAEWOULDBLOCK:
    case WSAENOBUFS:
        return SendFailure::would_block;
    case WSAEHOSTUNREACH:
    case WSAENETUNREACH:
    case WSAEADDRNOTAVAIL:
    case WSAEACCES:
    case WSAEAFNOSUPPORT:
    case WSAEFAULT:                  // an IPv6 address for an IPv4 socket
        return SendFailure::refused; // about the destination, cut up or not
    case WSAEMSGSIZE:
        return segments ? SendFailure::message_not_cut : SendFailure::refused;
    default:
        return segments ? SendFailure::segments_not_taken : SendFailure::refused;
    }
}

[[nodiscard]] Status change_group(SocketHandle socket, int option, const IpAddress& group,
                                  std::uint32_t interface_index, const char* what) {
    GROUP_REQ request{};
    request.gr_interface = interface_index;
    const SockAddr address = to_sockaddr(Address{.ip = group, .port = 0});
    std::memcpy(&request.gr_group, &address.storage, sizeof(request.gr_group));
    return set_native(socket, group.is_v4() ? IPPROTO_IP : IPPROTO_IPV6, option, request, what);
}

} // namespace

Result<IoResult> send_to(SocketHandle socket, IpFamily family, ConstBuffer data,
                         const Address& to) {
    SockAddr raw = to_sockaddr(to, family);
    const int error = send_one(socket, raw, {.data = data});
    if (error == 0) {
        return IoResult::done(data.size());
    }
    if (would_block(error)) {
        return IoResult::blocked();
    }
    return socket_error(error, "sendto");
}

SendOutcome send_messages(SocketHandle socket, IpFamily family,
                          std::span<const OutgoingMessage> messages) {
    SendOutcome outcome;
    for (const OutgoingMessage& message : messages) {
        SockAddr to = to_sockaddr(*message.to, family);
        outcome.error = send_one(socket, to, message);
        outcome.failure = classify(outcome.error, message.segment != 0);
        if (outcome.failure != SendFailure::none) {
            break;
        }
        ++outcome.sent;
    }
    return outcome;
}

Result<std::size_t> receive_messages(SocketHandle socket, std::span<ReceiveSlot> slots,
                                     bool details) {
    std::size_t filled = 0;
    while (filled < slots.size()) {
        const int error = receive_one(socket, slots[filled], details);
        if (error == 0) {
            ++filled;
            continue;
        }
        // An error after datagrams arrived is reported by the next call, if it lasts.
        if (filled > 0 || would_block(error)) {
            break;
        }
        return socket_error(error, "recvfrom");
    }
    return filled;
}

UdpOffload enable_offload(SocketHandle socket) {
    UdpOffload offload;
    DWORD segment = 0;
    int length = sizeof(segment);
    offload.segmented_send = ::getsockopt(native(socket), IPPROTO_UDP, UDP_SEND_MSG_SIZE,
                                          reinterpret_cast<char*>(&segment), &length) == 0;
    // The value is the largest merged run, which every receive buffer must then hold: the payload
    // of a full IP packet. Only WSARecvMsg tells the size of the datagrams in it.
    constexpr DWORD kMaxMerged = 65535 - 8;
    offload.merged_receive =
        receive_message_function(socket) != nullptr &&
        ::setsockopt(native(socket), IPPROTO_UDP, UDP_RECV_MAX_COALESCED_SIZE,
                     reinterpret_cast<const char*>(&kMaxMerged), sizeof(kMaxMerged)) == 0;
    return offload;
}

Error send_error(int error) {
    return socket_error(error, "send");
}

Status enable_packet_info(SocketHandle socket, IpFamily family, bool dual_stack) {
    if (receive_message_function(socket) == nullptr) {
        return Error(Errc::unsupported, "this Winsock provider has no WSARecvMsg");
    }
    constexpr DWORD kOn = 1;
    if (family == IpFamily::v6) {
        DEGITX_TRY(set_native(socket, IPPROTO_IPV6, IPV6_PKTINFO, kOn, "setsockopt(IPV6_PKTINFO)"));
    }
    if (family == IpFamily::v4 || dual_stack) {
        return set_native(socket, IPPROTO_IP, IP_PKTINFO, kOn, "setsockopt(IP_PKTINFO)");
    }
    return {};
}

Status join_group(SocketHandle socket, const IpAddress& group, std::uint32_t interface_index) {
    return change_group(socket, MCAST_JOIN_GROUP, group, interface_index,
                        "setsockopt(MCAST_JOIN_GROUP)");
}

Status leave_group(SocketHandle socket, const IpAddress& group, std::uint32_t interface_index) {
    return change_group(socket, MCAST_LEAVE_GROUP, group, interface_index,
                        "setsockopt(MCAST_LEAVE_GROUP)");
}

Status set_multicast_interface(SocketHandle socket, IpFamily family,
                               std::uint32_t interface_index) {
    if (family == IpFamily::v6) {
        return set_native(socket, IPPROTO_IPV6, IPV6_MULTICAST_IF,
                          static_cast<DWORD>(interface_index), "setsockopt(IPV6_MULTICAST_IF)");
    }
    // An address, or an interface index as 0.x.x.x.
    return set_native(socket, IPPROTO_IP, IP_MULTICAST_IF,
                      static_cast<DWORD>(::htonl(interface_index)), "setsockopt(IP_MULTICAST_IF)");
}

} // namespace degitx::net::detail
