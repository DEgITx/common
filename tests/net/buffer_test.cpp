// ReceiveBuffer, SendBuffer and TokenBucket.

#include <degitx/net/receive_buffer.hpp>
#include <degitx/net/send_buffer.hpp>
#include <degitx/net/token_bucket.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <random>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace degitx::net {
namespace {

using namespace std::chrono_literals;

// fits_at() converts from double seconds: allow a microsecond of rounding.
void expect_near(TokenBucket::TimePoint actual, TokenBucket::TimePoint expected) {
    EXPECT_GE(actual, expected - 1us);
    EXPECT_LE(actual, expected + 1us);
}

void put(ReceiveBuffer& buffer, std::string_view text) {
    const std::span<std::byte> space = buffer.prepare(text.size());
    ASSERT_GE(space.size(), text.size());
    std::memcpy(space.data(), text.data(), text.size());
    buffer.commit(text.size());
}

// The data of `buffer` as text.
std::string text_of(const ReceiveBuffer& buffer) {
    return std::string(buffer.text());
}

// Everything queued in `buffer`, in order, as text.
std::string contents(const SendBuffer& buffer) {
    std::vector<ConstBuffer> slices(buffer.chunk_count());
    const std::size_t count = buffer.gather(slices, std::numeric_limits<std::size_t>::max());
    std::string text;
    for (std::size_t i = 0; i < count; ++i) {
        text.append(reinterpret_cast<const char*>(slices[i].data()), slices[i].size());
    }
    return text;
}

// --- ReceiveBuffer ---------------------------------------------------------------------------

TEST(ReceiveBufferTest, StartsUnallocated) {
    const ReceiveBuffer buffer;
    EXPECT_EQ(buffer.capacity(), 0U);
    EXPECT_TRUE(buffer.empty());
    EXPECT_TRUE(buffer.data().empty());
    EXPECT_EQ(ReceiveBuffer(100).capacity(), 256U);
}

TEST(ReceiveBufferTest, CommitsAndConsumes) {
    ReceiveBuffer buffer;
    put(buffer, "hello ");
    put(buffer, "world");
    EXPECT_EQ(buffer.text(), "hello world");
    EXPECT_EQ(buffer.size(), 11U);
    EXPECT_GE(buffer.capacity(), ReceiveBuffer::kMinCapacity);
    buffer.consume(6);
    EXPECT_EQ(buffer.text(), "world");
    buffer.data()[0] = std::byte{'W'}; // in-place transforms
    EXPECT_EQ(buffer.text(), "World");
    buffer.consume(5);
    EXPECT_TRUE(buffer.empty());
}

TEST(ReceiveBufferTest, PrepareMayReturnMoreThanAsked) {
    ReceiveBuffer buffer;
    const std::span<std::byte> space = buffer.prepare(10);
    EXPECT_GE(space.size(), ReceiveBuffer::kMinCapacity);
    buffer.commit(0);
    EXPECT_TRUE(buffer.empty());
}

TEST(ReceiveBufferTest, CompactsInsteadOfGrowing) {
    ReceiveBuffer buffer(1024);
    const std::string block(1000, 'a');
    put(buffer, block);
    buffer.consume(990);
    // 10 bytes left; asking for 1000 more fits after moving them to the front.
    const std::size_t capacity = buffer.capacity();
    const std::span<std::byte> space = buffer.prepare(1000);
    EXPECT_EQ(buffer.capacity(), capacity);
    EXPECT_GE(space.size(), 1000U);
    EXPECT_EQ(buffer.text(), std::string(10, 'a'));
}

TEST(ReceiveBufferTest, GrowsKeepingData) {
    ReceiveBuffer buffer;
    std::string expected;
    for (int i = 0; i < 100; ++i) {
        const std::string chunk(997, static_cast<char>('a' + (i % 26)));
        put(buffer, chunk);
        expected += chunk;
    }
    EXPECT_EQ(buffer.text(), expected);
    EXPECT_GE(buffer.capacity(), expected.size());
    buffer.consume(expected.size());
    EXPECT_TRUE(buffer.empty());
}

TEST(ReceiveBufferTest, ShrinksAfterABigMessage) {
    ReceiveBuffer buffer;
    put(buffer, std::string(1 << 20, 'x'));
    buffer.consume(buffer.size());
    const std::size_t big = buffer.capacity();
    EXPECT_GE(big, std::size_t{1} << 20);
    // Small messages from now on: demand falls and the allocation follows.
    for (int i = 0; i < 200; ++i) {
        put(buffer, "small message");
        buffer.consume(buffer.size());
    }
    EXPECT_LE(buffer.capacity(), big / 4);
    EXPECT_GE(buffer.capacity(), ReceiveBuffer::kMinCapacity);
}

TEST(ReceiveBufferTest, DecayShrinksAnIdleBuffer) {
    ReceiveBuffer buffer;
    put(buffer, std::string(256 * 1024, 'x'));
    buffer.consume(buffer.size());
    const std::size_t before = buffer.capacity();
    buffer.decay(); // received since the last tick: left alone
    EXPECT_EQ(buffer.capacity(), before);
    for (int i = 0; i < 40; ++i) {
        buffer.decay();
    }
    EXPECT_EQ(buffer.capacity(), ReceiveBuffer::kMinCapacity);
}

TEST(ReceiveBufferTest, DecayKeepsAStalledPartialMessage) {
    ReceiveBuffer buffer;
    static_cast<void>(buffer.prepare(512 * 1024)); // a length prefix promised this much
    put(buffer, "partial");
    for (int i = 0; i < 40; ++i) {
        buffer.decay();
    }
    EXPECT_EQ(buffer.text(), "partial");
    EXPECT_LT(buffer.capacity(), std::size_t{512} * 1024);
}

// What a connection relies on to avoid the growth steps: it knows the message size from its
// length prefix and asks for the rest of the message.
TEST(ReceiveBufferTest, AskingForTheWholeMessageAllocatesOnce) {
    constexpr std::size_t kMessage = std::size_t{1} << 20U;
    ReceiveBuffer buffer;
    std::size_t allocations = 0;
    std::size_t capacity = 0;
    while (buffer.size() < kMessage) {
        const std::span<std::byte> space = buffer.prepare(kMessage - buffer.size());
        const std::size_t read = (std::min)(std::size_t{16} * 1024, space.size());
        std::memset(space.data(), 'x', read);
        buffer.commit(read);
        if (buffer.capacity() != capacity) {
            capacity = buffer.capacity();
            ++allocations;
        }
    }
    EXPECT_EQ(allocations, 1U);
}

// A reader offers a fixed chunk however small the messages are. Judged by the bytes that arrive,
// the buffer would shrink below the chunk and grow back on every message.
TEST(ReceiveBufferTest, SmallMessagesReadInBigChunksKeepTheAllocation) {
    constexpr std::size_t kChunk = std::size_t{64} * 1024;
    ReceiveBuffer buffer;
    for (int i = 0; i < 200; ++i) {
        ASSERT_GE(buffer.prepare(kChunk).size(), kChunk);
        const std::size_t capacity = buffer.capacity();
        buffer.commit(100);
        buffer.consume(100);
        ASSERT_EQ(buffer.capacity(), capacity) << "message " << i;
    }
}

// Shrinking a mostly full buffer would copy its data for a small gain, and the next byte would
// copy it again to grow back.
TEST(ReceiveBufferTest, DecayLeavesAMostlyFullBufferAlone) {
    ReceiveBuffer buffer;
    put(buffer, std::string(std::size_t{64} * 1024, 'x'));
    put(buffer, "x");
    const std::size_t capacity = buffer.capacity();
    for (int cycle = 0; cycle < 20; ++cycle) {
        for (int tick = 0; tick < 3; ++tick) {
            buffer.decay();
        }
        put(buffer, "x");
        ASSERT_EQ(buffer.capacity(), capacity) << "cycle " << cycle;
    }
}

TEST(ReceiveBufferTest, MatchesAStreamUnderRandomTraffic) {
    std::minstd_rand random(1234);
    const auto below = [&random](std::size_t limit) {
        return random() % limit;
    };
    ReceiveBuffer buffer;
    std::string reference;
    char next = 0;
    for (int round = 0; round < 2000; ++round) {
        std::string arrived(below(5000), '\0');
        for (char& c : arrived) {
            c = next++;
        }
        put(buffer, arrived);
        reference += arrived;
        const std::size_t parsed = below(buffer.size() + 1);
        buffer.consume(parsed);
        reference.erase(0, parsed);
        if (round % 7 == 0) {
            buffer.compact();
        }
        if (round % 5 == 0) {
            buffer.decay();
        }
        ASSERT_EQ(text_of(buffer), reference) << "round " << round;
        ASSERT_LE(buffer.size(), buffer.capacity());
    }
}

TEST(ReceiveBufferTest, ClearResetAndMove) {
    ReceiveBuffer buffer;
    put(buffer, "data");
    const std::size_t capacity = buffer.capacity();
    buffer.clear();
    EXPECT_TRUE(buffer.empty());
    EXPECT_EQ(buffer.capacity(), capacity);

    put(buffer, "moved");
    ReceiveBuffer moved(std::move(buffer));
    EXPECT_EQ(moved.text(), "moved");
    EXPECT_EQ(buffer.capacity(), 0U); // NOLINT(bugprone-use-after-move): defined state
    EXPECT_TRUE(buffer.empty());      // NOLINT(bugprone-use-after-move)
    put(buffer, "reused");            // NOLINT(bugprone-use-after-move)
    EXPECT_EQ(buffer.text(), "reused");

    buffer = std::move(moved);
    EXPECT_EQ(buffer.text(), "moved");
    buffer.reset();
    EXPECT_EQ(buffer.capacity(), 0U);
}

TEST(ReceiveBufferDeathTest, BoundsAreChecked) {
    ReceiveBuffer buffer;
    put(buffer, "abc");
    EXPECT_DEATH_IF_SUPPORTED(buffer.consume(4), "consume");
    EXPECT_DEATH_IF_SUPPORTED(
        {
            const std::size_t free = buffer.prepare(1).size();
            buffer.commit(free + 1);
        },
        "commit");
}

// --- SendBuffer ------------------------------------------------------------------------------

TEST(SendBufferTest, PacksSmallCopiesIntoOneChunk) {
    SendBuffer buffer;
    EXPECT_TRUE(buffer.empty());
    EXPECT_TRUE(buffer.front().empty());
    buffer.append(std::string_view("GET / HTTP/1.1\r\n"));
    buffer.append(std::string_view("Host: x\r\n"));
    buffer.append(std::string_view("\r\n"));
    EXPECT_EQ(buffer.chunk_count(), 1U);
    EXPECT_EQ(buffer.size(), 27U);
    EXPECT_EQ(contents(buffer), "GET / HTTP/1.1\r\nHost: x\r\n\r\n");
    EXPECT_EQ(buffer.allocated(), SendBuffer::kMinChunkCapacity);
}

TEST(SendBufferTest, BlocksGrowOnlyForARunOfSmallMessages) {
    // A header in front of each large message: each needs a block of its own, a small one.
    SendBuffer messages;
    for (int i = 0; i < 10; ++i) {
        messages.append(std::string_view("header"));
        messages.append(std::vector<std::byte>(16384));
    }
    EXPECT_EQ(messages.chunk_count(), 20U);
    EXPECT_EQ(messages.allocated(), 10 * (16384 + SendBuffer::kMinChunkCapacity));

    SendBuffer burst;
    for (int i = 0; i < 50; ++i) {
        burst.append(std::string(100, 'x'));
    }
    EXPECT_EQ(burst.chunk_count(), 2U);
    EXPECT_EQ(burst.allocated(), SendBuffer::kMinChunkCapacity + SendBuffer::kChunkCapacity);
}

TEST(SendBufferTest, AdoptsLargeStringsAndVectors) {
    SendBuffer buffer;
    buffer.append(std::string_view("header"));
    std::string body(5000, 'b');
    const char* body_data = body.data();
    buffer.append(std::move(body));
    std::vector<std::byte> blob(2000, std::byte{'c'});
    const std::byte* blob_data = blob.data();
    buffer.append(std::move(blob));
    EXPECT_EQ(buffer.chunk_count(), 3U);

    std::array<ConstBuffer, 8> slices{};
    ASSERT_EQ(buffer.gather(slices), 3U);
    // Taken over, not copied.
    EXPECT_EQ(reinterpret_cast<const char*>(slices[1].data()), body_data);
    EXPECT_EQ(slices[2].data(), blob_data);
    EXPECT_EQ(contents(buffer), "header" + std::string(5000, 'b') + std::string(2000, 'c'));

    // Small owned values are packed like copies.
    buffer.append(std::string("tail"));
    EXPECT_EQ(buffer.chunk_count(), 4U);
    buffer.append(std::vector<std::byte>(3, std::byte{'!'}));
    EXPECT_EQ(buffer.chunk_count(), 4U);
    EXPECT_TRUE(contents(buffer).ends_with("tail!!!"));
    buffer.append(std::vector<std::uint8_t>(2, std::uint8_t{'?'}));
    EXPECT_EQ(buffer.chunk_count(), 4U);

    std::vector<std::uint8_t> octets(3000, std::uint8_t{'d'});
    const std::uint8_t* octets_data = octets.data();
    buffer.append(std::move(octets));
    ASSERT_EQ(buffer.gather(slices), 5U);
    EXPECT_EQ(reinterpret_cast<const std::uint8_t*>(slices[4].data()), octets_data);
    EXPECT_TRUE(contents(buffer).ends_with("tail!!!??" + std::string(3000, 'd')));
}

// Adopted storage usually has free capacity. It was counted when queued but only the bytes were
// dropped when sent, so allocated() grew for the life of the connection until it crossed the
// high-water mark of a peer that kept up.
TEST(SendBufferTest, AllocatedForgetsTheWholeAdoptedStorage) {
    SendBuffer buffer;
    for (int i = 0; i < 100; ++i) {
        std::string text(2000, 'a');
        text.reserve(6000);
        std::vector<std::byte> bytes(2000);
        bytes.reserve(6000);
        std::vector<std::uint8_t> octets(2000);
        octets.reserve(6000);
        buffer.append(std::move(text));
        buffer.append(std::move(bytes));
        buffer.append(std::move(octets));
        EXPECT_GE(buffer.allocated(), 18000U);
        buffer.pop_front(6000);
        ASSERT_EQ(buffer.allocated(), 0U) << "round " << i;
    }
}

TEST(SendBufferTest, PopFrontAcrossChunks) {
    SendBuffer buffer;
    buffer.append(std::string(3000, 'a'));
    buffer.append(std::string(3000, 'b'));
    buffer.append(std::string_view("ccc"));
    buffer.pop_front(10);
    EXPECT_EQ(buffer.size(), 5993U);
    EXPECT_EQ(buffer.front().size(), 2990U);
    buffer.pop_front(2990 + 2999);
    EXPECT_EQ(contents(buffer), "bccc");
    buffer.pop_front(4);
    EXPECT_TRUE(buffer.empty());
    EXPECT_EQ(buffer.chunk_count(), 0U);
}

TEST(SendBufferTest, AppendSlotBuildsInPlace) {
    SendBuffer buffer;
    const std::span<std::byte> slot = buffer.append_slot(4);
    ASSERT_EQ(slot.size(), 4U);
    std::memcpy(slot.data(), "abcd", 4);
    buffer.append(std::string_view("ef"));
    EXPECT_EQ(contents(buffer), "abcdef");
    EXPECT_TRUE(buffer.append_slot(0).empty());
    EXPECT_EQ(buffer.chunk_count(), 1U);
}

TEST(SendBufferTest, GatherViewsSurviveAppends) {
    SendBuffer buffer;
    buffer.append(std::string_view("first"));
    std::array<ConstBuffer, 4> slices{};
    ASSERT_EQ(buffer.gather(slices), 1U);
    const ConstBuffer first = slices[0];
    // Grow the chunk vector a lot; the queued bytes must stay where they were.
    for (int i = 0; i < 100; ++i) {
        buffer.append(std::string(2000, 'x'));
    }
    EXPECT_EQ(std::string_view(reinterpret_cast<const char*>(first.data()), first.size()), "first");
}

TEST(SendBufferTest, GatherStopsAtTheByteLimitButTakesOneChunk) {
    SendBuffer buffer;
    for (int i = 0; i < 10; ++i) {
        buffer.append(std::string(2000, 'x'));
    }
    std::array<ConstBuffer, 16> slices{};
    EXPECT_EQ(buffer.gather(slices, 5000), 3U);
    EXPECT_EQ(buffer.gather(slices, 1), 1U);
    EXPECT_EQ(buffer.gather(std::span(slices).first(2)), 2U);
    EXPECT_EQ(buffer.gather(std::span<ConstBuffer>()), 0U);
}

TEST(SendBufferTest, ReusesADrainedBlock) {
    SendBuffer buffer;
    buffer.append(std::string_view("ping"));
    buffer.pop_front(4);
    EXPECT_EQ(buffer.allocated(), SendBuffer::kMinChunkCapacity); // kept as the spare
    buffer.append(std::string_view("pong"));
    EXPECT_EQ(buffer.allocated(), SendBuffer::kMinChunkCapacity); // and reused
    EXPECT_EQ(contents(buffer), "pong");

    // A payload-sized block is not kept.
    buffer.pop_front(4);
    buffer.append(std::span<const std::byte>(std::vector<std::byte>(100000)));
    buffer.pop_front(100000);
    EXPECT_EQ(buffer.allocated(), SendBuffer::kMinChunkCapacity);
}

TEST(SendBufferTest, DecayFreesAnIdleBuffer) {
    SendBuffer buffer;
    buffer.append(std::string_view("ping"));
    buffer.decay();
    buffer.decay(); // pending data is kept, however long it waits
    EXPECT_EQ(contents(buffer), "ping");
    buffer.append(std::string_view("pong"));
    buffer.pop_front(8);
    buffer.decay(); // used since the previous tick
    EXPECT_EQ(buffer.allocated(), SendBuffer::kMinChunkCapacity);
    buffer.decay();
    EXPECT_EQ(buffer.allocated(), 0U);
    buffer.append(std::string_view("again"));
    EXPECT_EQ(contents(buffer), "again");
}

TEST(SendBufferTest, MatchesAStreamUnderRandomTraffic) {
    std::minstd_rand random(7);
    const auto below = [&random](std::size_t limit) {
        return random() % limit;
    };
    SendBuffer buffer;
    std::string reference;
    char next = 0;
    for (int round = 0; round < 2000; ++round) {
        std::string message(below(6000), '\0');
        for (char& c : message) {
            c = next++;
        }
        reference += message;
        switch (below(4)) {
        case 0:
            buffer.append(std::string_view(message));
            break;
        case 1:
            buffer.append(std::vector<std::uint8_t>(message.begin(), message.end()));
            break;
        case 2:
            if (const std::span<std::byte> slot = buffer.append_slot(message.size());
                !slot.empty()) {
                std::memcpy(slot.data(), message.data(), message.size());
            }
            break;
        default:
            buffer.append(std::move(message));
            break;
        }
        const std::size_t sent = below(buffer.size() + 1);
        buffer.pop_front(sent);
        reference.erase(0, sent);
        if (round % 5 == 0) {
            buffer.decay();
        }
        ASSERT_EQ(buffer.size(), reference.size()) << "round " << round;
        ASSERT_EQ(contents(buffer), reference) << "round " << round;
        ASSERT_GE(buffer.allocated(), buffer.size()) << "round " << round;
    }
}

TEST(SendBufferTest, BacklogThatNeverDrains) {
    SendBuffer buffer;
    std::size_t expected = 0;
    for (int round = 0; round < 1000; ++round) {
        buffer.append(std::string(1500, 'x'));
        expected += 1500;
        buffer.pop_front(1000);
        expected -= 1000;
        ASSERT_EQ(buffer.size(), expected);
    }
    EXPECT_LE(buffer.chunk_count(), 1000U);
    EXPECT_EQ(contents(buffer), std::string(expected, 'x'));
}

TEST(SendBufferTest, MoveAndClear) {
    SendBuffer buffer;
    buffer.append(std::string_view("data"));
    SendBuffer moved(std::move(buffer));
    EXPECT_EQ(contents(moved), "data");
    EXPECT_TRUE(buffer.empty());          // NOLINT(bugprone-use-after-move): defined state
    EXPECT_EQ(buffer.allocated(), 0U);    // NOLINT(bugprone-use-after-move)
    buffer.append(std::string_view("x")); // NOLINT(bugprone-use-after-move)
    buffer = std::move(moved);
    EXPECT_EQ(contents(buffer), "data");
    buffer.clear();
    EXPECT_TRUE(buffer.empty());
    EXPECT_EQ(buffer.allocated(), 0U);
}

TEST(SendBufferDeathTest, PopPastTheEndIsChecked) {
    SendBuffer buffer;
    buffer.append(std::string_view("abc"));
    EXPECT_DEATH_IF_SUPPORTED(buffer.pop_front(4), "pop_front");
}

// --- TokenBucket -----------------------------------------------------------------------------

TEST(TokenBucketTest, UnlimitedByDefault) {
    TokenBucket bucket;
    const TokenBucket::TimePoint now{};
    EXPECT_FALSE(bucket.limited());
    EXPECT_TRUE(bucket.take(1'000'000'000, now));
    EXPECT_FALSE(bucket.in_debt(now));
    EXPECT_EQ(bucket.fits_at(1'000'000, now), now);
    EXPECT_FALSE(TokenBucket(0, 100, now).limited());
}

TEST(TokenBucketTest, BurstThenRate) {
    const TokenBucket::TimePoint start{};
    TokenBucket bucket(1000, 500, start); // 1000 B/s, bursts of 500
    EXPECT_TRUE(bucket.take(500, start));
    EXPECT_FALSE(bucket.take(1, start));
    expect_near(bucket.fits_at(100, start), start + 100ms);
    EXPECT_FALSE(bucket.take(100, start + 99ms));
    EXPECT_TRUE(bucket.take(100, start + 101ms));
    // Never more than the depth accumulates.
    EXPECT_TRUE(bucket.take(500, start + 10s));
    EXPECT_FALSE(bucket.take(1, start + 10s));
}

TEST(TokenBucketTest, DebtIsRepaidAtTheRate) {
    const TokenBucket::TimePoint start{};
    TokenBucket bucket(1000, 100, start);
    bucket.spend(1100, start); // 1000 into debt
    EXPECT_TRUE(bucket.in_debt(start));
    expect_near(bucket.fits_at(1, start), start + 1001ms);
    EXPECT_TRUE(bucket.in_debt(start + 999ms));
    EXPECT_FALSE(bucket.in_debt(start + 1001ms));
    // A time before the last refill changes nothing.
    EXPECT_FALSE(bucket.take(50, start + 500ms));
}

TEST(TokenBucketTest, MoreThanTheDepthFitsWhenFull) {
    const TokenBucket::TimePoint start{};
    TokenBucket bucket(100, 10, start);
    EXPECT_TRUE(bucket.take(10, start));
    expect_near(bucket.fits_at(1000, start), start + 100ms); // full again; take() still refuses
    EXPECT_FALSE(bucket.take(1000, start + 100ms));
}

} // namespace
} // namespace degitx::net
