// UdpSendBatch and UdpReceiveBatch: what arrives is what was added, whatever the kernel cuts up
// and merges on the way, and what becomes of a batch when the kernel refuses part of it.

#include <degitx/async/task.hpp>
#include <degitx/async/timeout.hpp>
#include <degitx/net/platform/socket_api.hpp>
#include <degitx/net/udp_batch.hpp>

#include <gtest/gtest.h>

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "async/loop_fixture.hpp"

#if defined(__linux__)
#include <netinet/in.h>
#include <sys/socket.h>
#endif

namespace degitx::net {
namespace {

using namespace std::chrono_literals;
using async::Task;

class UdpBatchTest : public async::test::LoopTest {};

INSTANTIATE_TEST_SUITE_P(Backends, UdpBatchTest, ::testing::ValuesIn(async::test::backends()),
                         async::test::backend_name);

const Address kLoopbackAnyPort{.ip = IpAddress::loopback(IpFamily::v4), .port = 0};

std::span<const std::byte> bytes(std::string_view text) {
    return std::as_bytes(std::span(text));
}

std::string text(std::span<const std::byte> data) {
    return {reinterpret_cast<const char*>(data.data()), data.size()};
}

// A datagram of one letter that tells its place, so that a reordered, merged or split one shows.
std::string numbered(std::size_t index, std::size_t size) {
    std::string datagram(size, static_cast<char>('a' + (index % 26)));
    return datagram;
}

// A pair of sockets with large buffers: a test's datagrams all fit.
struct Sockets {
    UdpSocket sender;
    UdpSocket receiver;
    Address from;
    Address to;

    Sockets(async::EventLoop& loop, const UdpOptions& sending, const UdpOptions& receiving,
            const Address& address = kLoopbackAnyPort)
        : sender(UdpSocket::bind(loop, address, sending).value()),
          receiver(UdpSocket::bind(loop, address, receiving).value()),
          from(sender.local_address().value()),
          to(receiver.local_address().value()) {
        static_cast<void>(receiver.set_receive_buffer_size(1 << 20));
    }
};

// Receives until `count` datagrams came.
Task<Result<std::vector<std::string>>> receive_all(UdpSocket* socket, std::size_t count,
                                                   Address from) {
    std::vector<std::string> received;
    UdpReceiveBatch batch(2000);
    while (received.size() < count) {
        DEGITX_CO_TRY(co_await socket->receive(batch));
        EXPECT_FALSE(batch.empty());
        std::size_t here = 0;
        for (const BatchDatagram& datagram : batch) {
            EXPECT_EQ(datagram.from, from);
            EXPECT_EQ(datagram.size, datagram.data.size());
            EXPECT_FALSE(datagram.truncated);
            received.push_back(text(datagram.data));
            ++here;
        }
        EXPECT_EQ(here, batch.size());
    }
    co_return received;
}

TEST_P(UdpBatchTest, EveryDatagramArrivesInOrder) {
    // Runs of equal size, a short one at their end, single ones, and an empty one.
    std::vector<std::string> sent;
    sent.reserve(113);
    for (std::size_t i = 0; i < 100; ++i) {
        sent.push_back(numbered(i, 1000));
    }
    sent.push_back(numbered(100, 123));
    for (std::size_t i = 0; i < 10; ++i) {
        sent.push_back(numbered(i, 16 + (i * 7)));
    }
    sent.emplace_back();
    sent.push_back(numbered(3, 5));

    for (const bool cut : {false, true}) {
        for (const bool merge : {false, true}) {
            SCOPED_TRACE(std::string(cut ? "cut by the kernel" : "sent singly") +
                         (merge ? ", merged" : ", received singly"));
            const auto loop = make_loop();
            Sockets sockets(*loop, {.offload = cut}, {.offload = merge});
            UdpSendBatch batch;
            for (const std::string& datagram : sent) {
                ASSERT_TRUE(batch.add(bytes(datagram), sockets.to));
            }
            EXPECT_EQ(batch.size(), sent.size());
            const UdpSendResult result = sockets.sender.try_send(batch);
            EXPECT_EQ(result.sent, sent.size());
            EXPECT_EQ(result.refused, 0U);
            EXPECT_FALSE(result.would_block);
            EXPECT_TRUE(batch.empty());
            EXPECT_EQ(batch.bytes(), 0U);
            const Result<std::vector<std::string>> received = async::sync_wait(
                *loop,
                async::with_timeout(receive_all(&sockets.receiver, sent.size(), sockets.from), 5s));
            ASSERT_TRUE(received.has_value()) << received.error().message();
            EXPECT_EQ(*received, sent);
        }
    }
}

TEST_P(UdpBatchTest, OneBatchToSeveralPeers) {
    const auto loop = make_loop();
    Sockets sockets(*loop, {.offload = true}, {.offload = true});
    UdpSocket other = UdpSocket::bind(*loop, kLoopbackAnyPort).value();
    const Address to_other = other.local_address().value();
    UdpSendBatch batch;
    for (std::size_t i = 0; i < 6; ++i) {
        ASSERT_TRUE(batch.add(bytes(numbered(i, 50)), i % 2 == 0 ? sockets.to : to_other));
    }
    const Result<UdpSendResult> result = async::sync_wait(*loop, sockets.sender.send(batch));
    EXPECT_EQ(result.value().sent, 6U);
    EXPECT_EQ(async::sync_wait(*loop, receive_all(&sockets.receiver, 3, sockets.from)).value(),
              (std::vector{numbered(0, 50), numbered(2, 50), numbered(4, 50)}));
    EXPECT_EQ(async::sync_wait(*loop, receive_all(&other, 3, sockets.from)).value(),
              (std::vector{numbered(1, 50), numbered(3, 50), numbered(5, 50)}));
}

TEST_P(UdpBatchTest, DualStackSocketsSendToBothFamilies) {
    const auto loop = make_loop();
    Result<UdpSocket> sender =
        UdpSocket::bind(*loop, {.ip = IpAddress::any(IpFamily::v6), .port = 0},
                        {.dual_stack = true, .offload = true});
    Result<UdpSocket> v6 =
        UdpSocket::bind(*loop, {.ip = IpAddress::loopback(IpFamily::v6), .port = 0});
    if (!sender || !v6) {
        GTEST_SKIP() << "no IPv6";
    }
    UdpSocket v4 = UdpSocket::bind(*loop, kLoopbackAnyPort).value();
    const std::uint16_t port = sender->local_address().value().port;
    UdpSendBatch batch;
    for (UdpSocket* socket : {&v4, &*v6}) {
        ASSERT_TRUE(batch.add(bytes("one"), socket->local_address().value()));
        ASSERT_TRUE(batch.add(bytes("two"), socket->local_address().value()));
    }
    EXPECT_EQ(sender->try_send(batch).sent, 4U);
    const std::vector<std::string> expected{"one", "two"};
    EXPECT_EQ(
        async::sync_wait(
            *loop, receive_all(&v4, 2, {.ip = IpAddress::loopback(IpFamily::v4), .port = port}))
            .value(),
        expected);
    EXPECT_EQ(
        async::sync_wait(
            *loop, receive_all(&*v6, 2, {.ip = IpAddress::loopback(IpFamily::v6), .port = port}))
            .value(),
        expected);
}

TEST_P(UdpBatchTest, NothingPending) {
    const auto loop = make_loop();
    for (const bool offload : {false, true}) {
        Sockets sockets(*loop, {}, {.offload = offload});
        UdpReceiveBatch batch(1500);
        EXPECT_EQ(batch.begin(), batch.end());
        ASSERT_TRUE(sockets.sender.try_send_to(bytes("one"), sockets.to).has_value());
        ASSERT_TRUE(async::sync_wait(*loop, sockets.receiver.receive(batch)).has_value());
        EXPECT_EQ(batch.size(), 1U);
        EXPECT_FALSE(sockets.receiver.try_receive(batch).value());
        EXPECT_TRUE(batch.empty()); // not the last contents again
        EXPECT_EQ(batch.begin(), batch.end());
        EXPECT_EQ(
            async::sync_wait(*loop, async::with_timeout(sockets.receiver.receive(batch), 10ms))
                .error(),
            Errc::timed_out);
    }
}

TEST_P(UdpBatchTest, ADatagramLargerThanItsBufferIsCutShort) {
    const auto loop = make_loop();
    Sockets sockets(*loop, {}, {.packet_info = true});
    ASSERT_TRUE(sockets.sender.try_send_to(bytes(numbered(0, 300)), sockets.to).has_value());
    ASSERT_TRUE(sockets.sender.try_send_to(bytes(numbered(1, 100)), sockets.to).has_value());
    UdpReceiveBatch batch(100, 1); // one buffer: one receive is one datagram
    ASSERT_TRUE(async::sync_wait(*loop, sockets.receiver.receive(batch)).has_value());
    ASSERT_EQ(batch.size(), 1U);
    const BatchDatagram cut = *batch.begin();
    EXPECT_TRUE(cut.truncated);
    EXPECT_EQ(text(cut.data), numbered(0, 100));
    EXPECT_EQ(cut.from, sockets.from);

    ASSERT_TRUE(async::sync_wait(*loop, sockets.receiver.receive(batch)).has_value());
    const BatchDatagram whole = *batch.begin();
    EXPECT_FALSE(whole.truncated);
    EXPECT_EQ(text(whole.data), numbered(1, 100));
    EXPECT_EQ(whole.to, sockets.to.ip); // a batch carries the packet information too
    EXPECT_NE(whole.interface_index, 0U);
}

TEST_P(UdpBatchTest, ARefusedDestinationDoesNotStopTheOthers) {
    const auto loop = make_loop();
    Sockets sockets(*loop, {.offload = true}, {});
    const bool segments = sockets.sender.offload().segmented_send;
    const Address nowhere{.ip = IpAddress::loopback(IpFamily::v6),
                          .port = 9}; // an IPv4 socket cannot
    UdpSendBatch batch;
    ASSERT_TRUE(batch.add(bytes("first"), sockets.to));
    for (int i = 0; i < 3; ++i) {
        ASSERT_TRUE(batch.add(bytes("lost"), nowhere));
    }
    ASSERT_TRUE(batch.add(bytes("last"), sockets.to));
    const UdpSendResult result = sockets.sender.try_send(batch);
    EXPECT_EQ(result.sent, 2U);
    EXPECT_EQ(result.refused, 3U);
    ASSERT_FALSE(result.error.has_value());
    EXPECT_NE(result.error.error().message().find("[::1]:9"), std::string::npos)
        << result.error.error().message();
    EXPECT_TRUE(batch.empty());
    EXPECT_EQ(sockets.sender.offload().segmented_send, segments); // not the kernel's fault
    EXPECT_EQ(async::sync_wait(*loop, receive_all(&sockets.receiver, 2, sockets.from)).value(),
              (std::vector<std::string>{"first", "last"}));
}

#if defined(__linux__)
// The kernel does not cut a run whose datagrams exceed the path's MTU; singly they are fragmented
// and arrive. (The MTU is set for the socket: the one of loopback is out of reach.)
TEST_P(UdpBatchTest, DatagramsAboveTheMtuGoSingly) {
    const auto loop = make_loop();
    const Address any_port{.ip = IpAddress::loopback(IpFamily::v6), .port = 0};
    if (!UdpSocket::bind(*loop, any_port)) {
        GTEST_SKIP() << "no IPv6";
    }
    Sockets sockets(*loop, {.offload = true}, {}, any_port);
    if (!sockets.sender.offload().segmented_send) {
        GTEST_SKIP() << "no segmented sends on this kernel";
    }
    const int mtu = 1280;
    ASSERT_EQ(::setsockopt(static_cast<int>(sockets.sender.native_handle()), IPPROTO_IPV6, IPV6_MTU,
                           &mtu, sizeof(mtu)),
              0);
    std::vector<std::string> sent;
    UdpSendBatch batch;
    for (std::size_t i = 0; i < 20; ++i) {
        sent.push_back(numbered(i, i < 10 ? 1500 : 1000));
        ASSERT_TRUE(batch.add(bytes(sent.back()), sockets.to));
    }
    EXPECT_EQ(sockets.sender.try_send(batch).sent, sent.size());
    EXPECT_EQ(
        async::sync_wait(*loop, receive_all(&sockets.receiver, sent.size(), sockets.from)).value(),
        sent);
}
#endif

// ---- What becomes of a batch, with a kernel that does as it is told ----

const Address kPeer{.ip = IpAddress::v4(10, 0, 0, 1), .port = 1000};
const Address kOther{.ip = IpAddress::v4(10, 0, 0, 2), .port = 1000};

// Takes messages until its script has a failure for one.
class FakeKernel {
public:
    // The failure of the `call`-th call, for the message after the first `taken`.
    void fail(std::size_t call, std::size_t taken, detail::SendFailure failure) {
        script_.push_back({call, taken, failure});
    }

    UdpSendResult send(UdpSendBatch& batch, UdpOffload& offload) {
        return detail::BatchSender::send(
            batch, offload, [this](std::span<const detail::OutgoingMessage> offered) {
                detail::SendOutcome outcome{.sent = offered.size()};
                for (const Step& step : script_) {
                    if (step.call == calls_) {
                        outcome = {.sent = step.taken, .failure = step.failure, .error = 1};
                    }
                }
                ++calls_;
                for (const detail::OutgoingMessage& message : offered.first(outcome.sent)) {
                    take(message);
                }
                return outcome;
            });
    }

    // What left, one entry per message: the datagrams in it, separated by '|'.
    std::vector<std::string> messages;
    [[nodiscard]] std::size_t calls() const { return calls_; }

private:
    struct Step {
        std::size_t call;
        std::size_t taken;
        detail::SendFailure failure;
    };

    void take(const detail::OutgoingMessage& message) {
        const std::string all = text(message.data);
        std::string cut;
        std::size_t count = 0;
        const std::size_t step = message.segment == 0 ? all.size() : message.segment;
        for (std::size_t at = 0; at < all.size(); at += step) {
            cut += (count++ == 0 ? "" : "|") + all.substr(at, step);
        }
        EXPECT_EQ(count, message.datagrams);
        messages.push_back(cut);
    }

    std::vector<Step> script_;
    std::size_t calls_ = 0;
};

void add(UdpSendBatch& batch, std::initializer_list<std::string_view> datagrams,
         const Address& to = kPeer) {
    for (const std::string_view datagram : datagrams) {
        ASSERT_TRUE(batch.add(bytes(datagram), to));
    }
}

TEST(UdpSendBatchTest, RunsAreWhatOneSegmentedSendCanCarry) {
    UdpSendBatch batch;
    add(batch, {"aaa", "bbb", "c"}); // a shorter one ends the run
    add(batch, {"d", "eee"});        // and a longer one cannot join
    add(batch, {"fff"}, kOther);
    add(batch, {"ggg"});
    UdpOffload offload{.segmented_send = true};
    FakeKernel kernel;
    EXPECT_EQ(kernel.send(batch, offload).sent, 7U);
    EXPECT_EQ(kernel.messages, (std::vector<std::string>{"aaa|bbb|c", "d", "eee", "fff", "ggg"}));
    EXPECT_EQ(kernel.calls(), 1U);

    // Without segmentation the same datagrams are messages of their own.
    add(batch, {"aaa", "bbb", "c"});
    offload.segmented_send = false;
    kernel.messages.clear();
    EXPECT_EQ(kernel.send(batch, offload).sent, 3U);
    EXPECT_EQ(kernel.messages, (std::vector<std::string>{"aaa", "bbb", "c"}));
}

TEST(UdpSendBatchTest, RunsEndAtTheKernelsLimits) {
    UdpOffload offload{.segmented_send = true};
    UdpSendBatch batch;
    const auto sizes = [&](std::size_t datagrams, std::size_t size) {
        std::vector<std::size_t> result;
        for (std::size_t i = 0; i < datagrams; ++i) {
            EXPECT_TRUE(batch.add(bytes(numbered(i, size)), kPeer));
        }
        static_cast<void>(detail::BatchSender::send(
            batch, offload, [&](std::span<const detail::OutgoingMessage> messages) {
                for (const detail::OutgoingMessage& message : messages) {
                    result.push_back(message.datagrams);
                }
                return detail::SendOutcome{.sent = messages.size()};
            }));
        return result;
    };
    EXPECT_EQ(sizes(65, 100), (std::vector<std::size_t>{64, 1}));  // UDP_MAX_SEGMENTS
    EXPECT_EQ(sizes(53, 1220), (std::vector<std::size_t>{52, 1})); // a full IP packet
}

TEST(UdpSendBatchTest, AFullSendBufferLeavesTheRestInTheBatch) {
    UdpSendBatch batch;
    add(batch, {"xx"}, kOther);
    add(batch, {"aaa", "bbb", "ccc", "d"});
    add(batch, {"ee"}, kOther);
    UdpOffload offload;
    FakeKernel kernel;
    kernel.fail(0, 3, detail::SendFailure::would_block); // in the middle of a run
    const UdpSendResult result = kernel.send(batch, offload);
    EXPECT_EQ(result.sent, 3U);
    EXPECT_EQ(result.refused, 0U);
    EXPECT_TRUE(result.would_block);
    EXPECT_EQ(batch.size(), 3U);
    EXPECT_EQ(batch.bytes(), 6U);

    add(batch, {"ff"}, kOther); // more may join behind them
    EXPECT_EQ(kernel.send(batch, offload).sent, 4U);
    EXPECT_EQ(kernel.messages,
              (std::vector<std::string>{"xx", "aaa", "bbb", "ccc", "d", "ee", "ff"}));
    EXPECT_TRUE(batch.empty());

    // Nothing at all taken, and everything but one whole run.
    for (const std::size_t taken : {0U, 1U}) {
        add(batch, {"aaa", "bbb"});
        add(batch, {"cc"}, kOther);
        offload.segmented_send = true;
        FakeKernel full;
        full.fail(0, taken, detail::SendFailure::would_block);
        EXPECT_EQ(full.send(batch, offload).sent, taken * 2);
        EXPECT_EQ(batch.size(), 3U - (taken * 2));
        EXPECT_EQ(full.send(batch, offload).sent, 3U - (taken * 2));
        EXPECT_EQ(full.messages, (std::vector<std::string>{"aaa|bbb", "cc"}));
    }
}

TEST(UdpSendBatchTest, ARefusedRunIsDroppedAndCounted) {
    UdpSendBatch batch;
    add(batch, {"aaa"}, kOther);
    add(batch, {"bbb", "ccc"});
    add(batch, {"ddd"}, kOther);
    UdpOffload offload{.segmented_send = true};
    FakeKernel kernel;
    kernel.fail(0, 1, detail::SendFailure::refused);
    const UdpSendResult result = kernel.send(batch, offload);
    EXPECT_EQ(result.sent, 2U);
    EXPECT_EQ(result.refused, 2U);
    EXPECT_FALSE(result.error.has_value());
    EXPECT_FALSE(result.would_block);
    EXPECT_EQ(kernel.messages, (std::vector<std::string>{"aaa", "ddd"}));
    EXPECT_TRUE(batch.empty());
}

TEST(UdpSendBatchTest, ARunTheKernelDoesNotCutGoesSingly) {
    UdpSendBatch batch;
    add(batch, {"aaa", "bbb"});
    add(batch, {"ccc", "ddd"}, kOther);
    UdpOffload offload{.segmented_send = true};
    FakeKernel kernel;
    kernel.fail(0, 0, detail::SendFailure::message_not_cut);
    EXPECT_EQ(kernel.send(batch, offload).sent, 4U);
    EXPECT_EQ(kernel.messages, (std::vector<std::string>{"aaa", "bbb", "ccc|ddd"}));
    EXPECT_TRUE(offload.segmented_send); // only that run
}

TEST(UdpSendBatchTest, ADeviceThatCutsNothingIsNotAskedAgain) {
    UdpSendBatch batch;
    add(batch, {"aaa", "bbb"});
    add(batch, {"ccc", "ddd"}, kOther);
    UdpOffload offload{.segmented_send = true};
    FakeKernel kernel;
    kernel.fail(0, 1, detail::SendFailure::segments_not_taken);
    EXPECT_EQ(kernel.send(batch, offload).sent, 4U);
    EXPECT_EQ(kernel.messages, (std::vector<std::string>{"aaa|bbb", "ccc", "ddd"}));
    EXPECT_FALSE(offload.segmented_send);
}

TEST(UdpSendBatchTest, ManyMessagesTakeSeveralCalls) {
    UdpSendBatch batch;
    std::vector<std::string> expected;
    for (std::size_t i = 0; i < 150; ++i) {
        expected.push_back(numbered(i, 1 + i)); // growing: no two share a run
        add(batch, {expected.back()});
    }
    UdpOffload offload{.segmented_send = true};
    FakeKernel kernel;
    kernel.fail(1, 10, detail::SendFailure::none); // a short count, as sendmmsg gives
    EXPECT_EQ(kernel.send(batch, offload).sent, 150U);
    EXPECT_EQ(kernel.messages, expected);
    EXPECT_EQ(kernel.calls(), 4U); // 64, 10, 64, 12
}

TEST(UdpSendBatchTest, RoomIsGivenAndReported) {
    UdpSendBatch batch(10);
    EXPECT_EQ(batch.capacity(), 10U);
    EXPECT_TRUE(batch.add(bytes("123456"), kPeer));
    EXPECT_FALSE(batch.add(bytes("12345"), kPeer));
    EXPECT_TRUE(batch.prepare(5).empty());
    EXPECT_EQ(batch.size(), 1U);

    const MutableBuffer room = batch.prepare(4);
    ASSERT_EQ(room.size(), 4U);
    room[0] = std::byte{'x'};
    room[1] = std::byte{'y'};
    batch.commit(2, kPeer); // less than was asked for
    EXPECT_EQ(batch.bytes(), 8U);
    UdpOffload offload;
    FakeKernel kernel;
    EXPECT_EQ(kernel.send(batch, offload).sent, 2U);
    EXPECT_EQ(kernel.messages, (std::vector<std::string>{"123456", "xy"}));

    EXPECT_TRUE(batch.add(bytes("1234567890"), kPeer)); // the whole capacity again
    batch.clear();
    EXPECT_TRUE(batch.empty());
    EXPECT_EQ(batch.bytes(), 0U);
}

TEST(UdpBatchDeathTest, MisuseIsChecked) {
    const auto too_large = [] {
        UdpSendBatch batch(10);
        static_cast<void>(batch.add(bytes("12345678901"), kPeer));
    };
    EXPECT_DEATH_IF_SUPPORTED(too_large(), "larger than its UdpSendBatch");
    const auto not_prepared = [] {
        UdpSendBatch batch(10);
        static_cast<void>(batch.prepare(2));
        batch.commit(3, kPeer);
    };
    EXPECT_DEATH_IF_SUPPORTED(not_prepared(), "more than prepare");
    const auto cleared_since = [] {
        UdpSendBatch batch(10);
        static_cast<void>(batch.prepare(2));
        batch.clear();
        batch.commit(2, kPeer);
    };
    EXPECT_DEATH_IF_SUPPORTED(cleared_since(), "more than prepare");
    const auto single_receive = [] {
        const auto loop = async::EventLoop::create().value();
        UdpSocket socket = UdpSocket::bind(*loop, kLoopbackAnyPort, {.offload = true}).value();
        std::array<std::byte, 16> buffer{};
        static_cast<void>(socket.try_receive_from(buffer));
        DEGITX_CHECK_MSG(socket.offload().merged_receive, "receive into a UdpReceiveBatch: no URO");
    };
    EXPECT_DEATH_IF_SUPPORTED(single_receive(), "receive into a UdpReceiveBatch");
}

} // namespace
} // namespace degitx::net
