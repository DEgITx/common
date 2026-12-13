#include <degitx/async/detail/timer_heap.hpp>
#include <degitx/core/random.hpp>

#include <gtest/gtest.h>

#include <chrono>
#include <cstdint>
#include <set>
#include <tuple>
#include <vector>

namespace degitx::async::detail {
namespace {

using std::chrono::milliseconds;

Clock::TimePoint at(std::int64_t ms) {
    return Clock::TimePoint(milliseconds(ms));
}

TEST(TimerHeapTest, OrdersByDeadlineThenSequence) {
    TimerHeap heap;
    EXPECT_TRUE(heap.empty());
    heap.schedule(0, at(30), 0);
    heap.schedule(1, at(10), 1);
    heap.schedule(2, at(20), 2);
    heap.schedule(3, at(10), 3); // same deadline as 1, scheduled later
    EXPECT_EQ(heap.size(), 4U);
    std::vector<std::uint32_t> order;
    while (!heap.empty()) {
        order.push_back(heap.top().id);
        heap.pop();
    }
    EXPECT_EQ(order, (std::vector<std::uint32_t>{1, 3, 2, 0}));
}

TEST(TimerHeapTest, EraseAndReschedule) {
    TimerHeap heap;
    for (std::uint32_t id = 0; id < 10; ++id) {
        heap.schedule(id, at(100 - std::int64_t{id}), id);
    }
    EXPECT_TRUE(heap.contains(9));
    EXPECT_TRUE(heap.erase(9));
    EXPECT_FALSE(heap.erase(9));
    EXPECT_FALSE(heap.contains(9));
    EXPECT_FALSE(heap.contains(1000)); // never seen
    heap.schedule(0, at(1), 20);       // moves the latest to the front
    EXPECT_EQ(heap.top().id, 0U);
    heap.schedule(0, at(1000), 21); // and to the back
    EXPECT_EQ(heap.top().id, 8U);
    EXPECT_EQ(heap.size(), 9U);
}

// Random operations against an ordered set.
TEST(TimerHeapTest, MatchesReferenceUnderRandomOperations) {
    constexpr std::uint32_t kIds = 64;
    TimerHeap heap;
    std::set<std::tuple<std::int64_t, std::uint64_t, std::uint32_t>> reference;
    std::vector<std::tuple<std::int64_t, std::uint64_t>> key(kIds);
    std::vector<bool> queued(kIds, false);
    Xoshiro256PlusPlus rng(42);
    std::uint64_t sequence = 0;
    for (int step = 0; step < 20000; ++step) {
        const auto id = static_cast<std::uint32_t>(uniform_below(rng, kIds));
        switch (uniform_below(rng, 3)) {
        case 0: { // schedule or move
            if (queued[id]) {
                reference.erase({std::get<0>(key[id]), std::get<1>(key[id]), id});
            }
            const auto deadline = static_cast<std::int64_t>(uniform_below(rng, 50));
            key[id] = {deadline, sequence};
            reference.insert({deadline, sequence, id});
            heap.schedule(id, at(deadline), sequence++);
            queued[id] = true;
            break;
        }
        case 1: // erase
            ASSERT_EQ(heap.erase(id), static_cast<bool>(queued[id]));
            if (queued[id]) {
                reference.erase({std::get<0>(key[id]), std::get<1>(key[id]), id});
                queued[id] = false;
            }
            break;
        default: // pop
            if (!reference.empty()) {
                const auto [deadline, seq, expected] = *reference.begin();
                ASSERT_EQ(heap.top().id, expected);
                ASSERT_EQ(heap.top().deadline, at(deadline));
                heap.pop();
                reference.erase(reference.begin());
                queued[expected] = false;
            }
            break;
        }
        ASSERT_EQ(heap.size(), reference.size());
        ASSERT_EQ(heap.contains(id), static_cast<bool>(queued[id]));
    }
}

} // namespace
} // namespace degitx::async::detail
