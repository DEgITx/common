// Channel<T>: buffering, waiting, closing, cancellation, and tasks on different threads.

#include <degitx/async/channel.hpp>
#include <degitx/async/task.hpp>
#include <degitx/async/task_scope.hpp>

#include <gtest/gtest.h>

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "async/task_helpers.hpp"

namespace degitx::async::test {
namespace {

Task<void> send_all(Channel<int>* channel, std::vector<int> values, std::vector<Status>* results) {
    for (const int value : values) {
        results->push_back(co_await channel->send(value));
    }
}

// Receives until the channel is closed and drained (pushes -1 for a cancelled receive).
Task<void> receive_all(Channel<int>* channel, std::vector<int>* out) {
    while (true) {
        Result<std::optional<int>> value = co_await channel->receive();
        if (!value) {
            out->push_back(-1);
            co_return;
        }
        if (!value->has_value()) {
            co_return;
        }
        out->push_back(**value);
    }
}

Task<void> receive_one(Channel<int>* channel, std::optional<Result<std::optional<int>>>* out) {
    out->emplace(co_await channel->receive());
}

TEST(ChannelTest, BufferedValuesKeepTheirOrder) {
    ManualLoop manual;
    Channel<int> channel(3);
    std::vector<Status> sent;
    std::vector<int> received;
    TaskScope scope(manual.loop());
    scope.spawn(send_all(&channel, {1, 2, 3}, &sent));
    manual.pump();
    EXPECT_EQ(sent.size(), 3U) << "three values fit without waiting";
    EXPECT_EQ(channel.size(), 3U);
    channel.close();
    scope.spawn(receive_all(&channel, &received));
    manual.pump();
    EXPECT_EQ(received, (std::vector<int>{1, 2, 3}));
    EXPECT_EQ(scope.size(), 0U);
}

TEST(ChannelTest, ReceiverWaitsAndGetsTheValueDirectly) {
    ManualLoop manual;
    Channel<int> channel(4);
    std::optional<Result<std::optional<int>>> received;
    TaskScope scope(manual.loop());
    scope.spawn(receive_one(&channel, &received));
    manual.pump();
    EXPECT_FALSE(received.has_value());
    EXPECT_EQ(channel.try_send(7), TrySend::sent);
    EXPECT_EQ(channel.size(), 0U) << "handed to the waiting receiver, not buffered";
    manual.pump();
    ASSERT_TRUE(received.has_value());
    ASSERT_TRUE(received->has_value());
    EXPECT_EQ(**received, 7);
}

TEST(ChannelTest, SenderWaitsWhileFull) {
    ManualLoop manual;
    Channel<int> channel(1);
    std::vector<Status> sent;
    TaskScope scope(manual.loop());
    scope.spawn(send_all(&channel, {1, 2, 3}, &sent));
    manual.pump();
    EXPECT_EQ(sent.size(), 1U);
    EXPECT_EQ(channel.try_receive(), 1);
    EXPECT_EQ(channel.size(), 1U) << "the waiting sender's value took the free place";
    manual.pump();
    EXPECT_EQ(sent.size(), 2U);
    EXPECT_EQ(channel.try_receive(), 2);
    manual.pump();
    EXPECT_EQ(channel.try_receive(), 3);
    manual.pump();
    EXPECT_EQ(sent.size(), 3U);
    EXPECT_EQ(scope.size(), 0U);
    for (const Status& status : sent) {
        EXPECT_TRUE(status.has_value());
    }
}

TEST(ChannelTest, CloseFailsWaitingAndLaterSends) {
    ManualLoop manual;
    Channel<int> channel(1);
    std::vector<Status> sent;
    TaskScope scope(manual.loop());
    scope.spawn(send_all(&channel, {1, 2}, &sent));
    manual.pump();
    ASSERT_EQ(sent.size(), 1U);
    channel.close();
    EXPECT_TRUE(channel.closed());
    manual.pump();
    ASSERT_EQ(sent.size(), 2U);
    EXPECT_EQ(sent[1], Errc::closed);
    EXPECT_EQ(channel.try_send(5), TrySend::closed);
    scope.spawn(send_all(&channel, {9}, &sent));
    manual.pump();
    EXPECT_EQ(sent.back(), Errc::closed);
    // The buffered value is still delivered, then the end of the stream.
    EXPECT_EQ(channel.try_receive(), 1);
    EXPECT_EQ(channel.try_receive(), std::nullopt);
    channel.close(); // again: nothing happens
}

TEST(ChannelTest, CloseEndsWaitingReceivers) {
    ManualLoop manual;
    Channel<int> channel(1);
    std::optional<Result<std::optional<int>>> a;
    std::optional<Result<std::optional<int>>> b;
    TaskScope scope(manual.loop());
    scope.spawn(receive_one(&channel, &a));
    scope.spawn(receive_one(&channel, &b));
    manual.pump();
    channel.close();
    manual.pump();
    ASSERT_TRUE(a.has_value() && b.has_value());
    ASSERT_TRUE(a->has_value() && b->has_value());
    EXPECT_FALSE(a->value().has_value());
    EXPECT_FALSE(b->value().has_value());
}

TEST(ChannelTest, CancelledReceiverLeaves) {
    ManualLoop manual;
    Channel<int> channel(1);
    std::optional<Result<std::optional<int>>> cancelled_value;
    std::optional<Result<std::optional<int>>> kept_value;
    TaskScope cancelled(manual.loop());
    TaskScope kept(manual.loop());
    cancelled.spawn(receive_one(&channel, &cancelled_value));
    kept.spawn(receive_one(&channel, &kept_value));
    manual.pump();
    cancelled.request_stop();
    manual.pump();
    ASSERT_TRUE(cancelled_value.has_value());
    EXPECT_EQ(*cancelled_value, Errc::cancelled);
    EXPECT_EQ(channel.try_send(4), TrySend::sent);
    manual.pump();
    ASSERT_TRUE(kept_value.has_value());
    EXPECT_EQ(kept_value->value(), 4);
}

TEST(ChannelTest, CancelledSenderSendsNothing) {
    ManualLoop manual;
    Channel<int> channel(1);
    std::vector<Status> sent;
    TaskScope scope(manual.loop());
    scope.spawn(send_all(&channel, {1, 2}, &sent));
    manual.pump();
    scope.request_stop();
    manual.pump();
    ASSERT_EQ(sent.size(), 2U);
    EXPECT_EQ(sent[1], Errc::cancelled);
    EXPECT_EQ(channel.try_receive(), 1);
    EXPECT_EQ(channel.try_receive(), std::nullopt);
}

TEST(ChannelTest, AlreadyCancelledOperationsDoNotWait) {
    ManualLoop manual;
    Channel<int> channel(1);
    std::optional<Result<std::optional<int>>> received;
    TaskScope scope(manual.loop());
    scope.request_stop();
    scope.spawn(receive_one(&channel, &received));
    manual.pump();
    ASSERT_TRUE(received.has_value());
    EXPECT_EQ(*received, Errc::cancelled);
    // A send that does not have to wait succeeds even when cancelled.
    std::vector<Status> sent;
    scope.spawn(send_all(&channel, {1, 2}, &sent));
    manual.pump();
    ASSERT_EQ(sent.size(), 2U);
    EXPECT_TRUE(sent[0].has_value());
    EXPECT_EQ(sent[1], Errc::cancelled);
}

TEST(ChannelTest, TryOperations) {
    Channel<int> channel(2);
    EXPECT_EQ(channel.capacity(), 2U);
    EXPECT_EQ(channel.try_receive(), std::nullopt);
    const int a = 1;
    EXPECT_EQ(channel.try_send(a), TrySend::sent); // lvalues are copied
    EXPECT_EQ(channel.try_send(2), TrySend::sent);
    EXPECT_EQ(channel.try_send(3), TrySend::full);
    EXPECT_EQ(channel.try_receive(), 1);
    EXPECT_EQ(channel.try_receive(), 2);
    EXPECT_EQ(channel.try_receive(), std::nullopt);
}

TEST(ChannelTest, CopiedValues) {
    Channel<std::string> channel(1);
    const std::string text = "kept";
    EXPECT_EQ(channel.try_send(text), TrySend::sent);
    EXPECT_EQ(text, "kept");
    std::string other = "other";
    EXPECT_EQ(channel.try_send(std::move(other)), TrySend::full);
    EXPECT_EQ(other, "other"); // NOLINT(bugprone-use-after-move): not moved from
    EXPECT_EQ(channel.try_receive(), "kept");
}

TEST(ChannelTest, MoveOnlyValues) {
    Channel<std::unique_ptr<int>> channel(1);
    auto value = std::make_unique<int>(5);
    EXPECT_EQ(channel.try_send(std::move(value)), TrySend::sent);
    auto other = std::make_unique<int>(6);
    EXPECT_EQ(channel.try_send(std::move(other)), TrySend::full);
    ASSERT_NE(other, nullptr) << "a failed try_send leaves the value alone";
    std::optional<std::unique_ptr<int>> received = channel.try_receive();
    ASSERT_TRUE(received.has_value());
    EXPECT_EQ(**received, 5);
}

TEST(ChannelDeathTest, CapacityMustBePositive) {
    EXPECT_DEATH_IF_SUPPORTED({ const Channel<int> channel(0); }, "at least 1");
}

// --- Tasks on different threads --------------------------------------------------------------

Task<void> produce(Channel<std::uint64_t>* channel, std::uint64_t first, std::uint64_t count) {
    for (std::uint64_t i = 0; i < count; ++i) {
        DEGITX_CHECK((co_await channel->send(first + i)).has_value());
    }
}

Task<std::uint64_t> consume(Channel<std::uint64_t>* channel, std::uint64_t expected) {
    std::uint64_t sum = 0;
    for (std::uint64_t i = 0; i < expected; ++i) {
        Result<std::optional<std::uint64_t>> value = co_await channel->receive();
        DEGITX_CHECK(value.has_value() && value->has_value());
        sum += **value;
    }
    co_return sum;
}

TEST(ChannelTest, TasksOnDifferentThreads) {
    // Each thread runs its own loop; a small capacity makes both sides wait often, so wake-ups
    // cross threads in both directions.
    constexpr std::uint64_t kPerProducer = 20'000;
    constexpr std::uint64_t kProducers = 3;
    Channel<std::uint64_t> channel(8);
    std::vector<std::thread> producers;
    for (std::uint64_t p = 0; p < kProducers; ++p) {
        producers.emplace_back([&channel, p] {
            auto loop = EventLoop::create();
            DEGITX_CHECK(loop.has_value());
            sync_wait(**loop, produce(&channel, p * kPerProducer, kPerProducer));
        });
    }
    auto loop = EventLoop::create();
    ASSERT_TRUE(loop.has_value());
    const std::uint64_t total = kPerProducer * kProducers;
    const std::uint64_t sum = sync_wait(**loop, consume(&channel, total));
    for (std::thread& producer : producers) {
        producer.join();
    }
    EXPECT_EQ(sum, total * (total - 1) / 2);
    EXPECT_EQ(channel.size(), 0U);
}

TEST(ChannelTest, PlainThreadFeedsATask) {
    constexpr std::uint64_t kCount = 10'000;
    Channel<std::uint64_t> channel(4);
    std::thread producer([&channel] {
        for (std::uint64_t i = 0; i < kCount;) {
            if (channel.try_send(i) == TrySend::sent) {
                ++i;
            } else {
                std::this_thread::yield();
            }
        }
    });
    auto loop = EventLoop::create();
    ASSERT_TRUE(loop.has_value());
    const std::uint64_t sum = sync_wait(**loop, consume(&channel, kCount));
    producer.join();
    EXPECT_EQ(sum, kCount * (kCount - 1) / 2);
}

} // namespace
} // namespace degitx::async::test
