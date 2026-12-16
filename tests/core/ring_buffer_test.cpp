#include <degitx/core/ring_buffer.hpp>

#include <gtest/gtest.h>
#include <support/tracked.hpp>

#include <algorithm>
#include <deque>
#include <functional>
#include <iterator>
#include <memory>
#include <random>
#include <ranges>
#include <stdexcept>
#include <string>
#include <vector>

namespace degitx {
namespace {

using test::ThrowingMoveTracked;
using test::Tracked;

static_assert(std::random_access_iterator<RingBuffer<int>::iterator>);
static_assert(std::random_access_iterator<RingBuffer<int>::const_iterator>);
static_assert(std::ranges::random_access_range<RingBuffer<int>>);

template <class T>
std::vector<int> values(const RingBuffer<T>& ring) {
    std::vector<int> out;
    for (const auto& e : ring) {
        if constexpr (std::is_same_v<T, int>) {
            out.push_back(e);
        } else {
            out.push_back(e.value());
        }
    }
    return out;
}

class RingBufferTest : public ::testing::Test {
protected:
    void SetUp() override {
        Tracked::reset();
        ThrowingMoveTracked::reset();
    }
    void TearDown() override {
        EXPECT_EQ(Tracked::counters.alive, 0) << "leaked or double-destroyed elements";
        EXPECT_EQ(ThrowingMoveTracked::counters.alive, 0);
    }
};

TEST_F(RingBufferTest, EmptyRingHoldsNoMemory) {
    RingBuffer<int> ring;
    EXPECT_TRUE(ring.empty());
    EXPECT_EQ(ring.capacity(), 0U);
    EXPECT_EQ(ring.begin(), ring.end());
    ring.push_back(1); // regression (dx): pushing into a zero-capacity ring is fine
    EXPECT_EQ(ring.capacity(), RingBuffer<int>::kMinCapacity);
    ring.pop_front();
    ring.shrink_to_fit();
    EXPECT_EQ(ring.capacity(), 0U);
}

TEST_F(RingBufferTest, FifoAcrossTheWrapAround) {
    RingBuffer<int> ring;
    ring.reserve(4);
    EXPECT_EQ(ring.capacity(), 4U);
    int next_in = 0;
    int next_out = 0;
    for (int round = 0; round < 10; ++round) {
        while (ring.size() < 3) {
            ring.push_back(next_in++);
        }
        EXPECT_EQ(ring.front(), next_out);
        ring.pop_front();
        ++next_out;
    }
    EXPECT_EQ(ring.capacity(), 4U); // never needed to grow
    EXPECT_EQ(values(ring), (std::vector<int>{next_out, next_out + 1}));
}

TEST_F(RingBufferTest, BothEnds) {
    RingBuffer<int> ring;
    ring.push_back(2);
    ring.push_front(1);
    ring.push_back(3);
    ring.emplace_front(0);
    EXPECT_EQ(values(ring), (std::vector<int>{0, 1, 2, 3}));
    EXPECT_EQ(ring.front(), 0);
    EXPECT_EQ(ring.back(), 3);
    EXPECT_EQ(ring[2], 2);
    ring.pop_back();
    ring.pop_front();
    EXPECT_EQ(values(ring), (std::vector<int>{1, 2}));
}

TEST_F(RingBufferTest, GrowsWithWrappedElementsAtEitherEnd) {
    for (const bool front : {false, true}) {
        RingBuffer<int> ring;
        ring.reserve(8);
        for (int i = 0; i < 6; ++i) {
            ring.push_back(i);
        }
        for (int i = 0; i < 4; ++i) {
            ring.pop_front(); // head moves to the middle of the block
        }
        for (int i = 6; i < 12; ++i) {
            ring.push_back(i); // wraps
        }
        ASSERT_EQ(ring.size(), 8U);
        if (front) {
            ring.push_front(3);
            EXPECT_EQ(values(ring), (std::vector<int>{3, 4, 5, 6, 7, 8, 9, 10, 11}));
        } else {
            ring.push_back(12);
            EXPECT_EQ(values(ring), (std::vector<int>{4, 5, 6, 7, 8, 9, 10, 11, 12}));
        }
        EXPECT_EQ(ring.capacity(), 16U);
    }
}

TEST_F(RingBufferTest, PopDestroysElements) {
    // Regression (librats): popped elements must not stay alive in their slots.
    RingBuffer<Tracked> ring;
    for (int i = 0; i < 5; ++i) {
        ring.emplace_back(i);
    }
    ring.pop_front();
    ring.pop_back();
    EXPECT_EQ(Tracked::counters.alive, 3);
    ring.clear();
    EXPECT_EQ(Tracked::counters.alive, 0);
}

TEST_F(RingBufferTest, NoDefaultConstructorNeeded) {
    // Regression (librats): T had to be default-constructible.
    struct NoDefault {
        explicit NoDefault(int v) : value(v) {}
        int value;
    };
    RingBuffer<NoDefault> ring;
    for (int i = 0; i < 20; ++i) {
        ring.emplace_back(i);
    }
    EXPECT_EQ(ring.back().value, 19);
}

TEST_F(RingBufferTest, MoveOnlyElements) {
    RingBuffer<std::unique_ptr<int>> ring;
    for (int i = 0; i < 10; ++i) {
        ring.push_back(std::make_unique<int>(i));
    }
    auto first = std::move(ring.front());
    ring.pop_front();
    EXPECT_EQ(*first, 0);
    RingBuffer<std::unique_ptr<int>> other = std::move(ring);
    EXPECT_EQ(*other.front(), 1);
    EXPECT_TRUE(ring.empty()); // NOLINT(bugprone-use-after-move): moved-from is specified empty
}

TEST_F(RingBufferTest, PushOfOwnElementDuringGrowth) {
    RingBuffer<std::string> ring;
    ring.reserve(2);
    ring.push_back("a string that is long enough to live on the heap");
    ring.push_back("second");
    ring.push_back(ring.front()); // grows while the argument refers into the old block
    ring.push_front(ring.back());
    EXPECT_EQ(ring.size(), 4U);
    EXPECT_EQ(ring[0], ring[1]);
    EXPECT_EQ(ring[3], ring[1]);
}

TEST_F(RingBufferTest, CopyAndMove) {
    RingBuffer<Tracked> ring;
    ring.reserve(4);
    for (int i = 0; i < 4; ++i) {
        ring.emplace_back(i);
    }
    ring.pop_front();
    ring.emplace_back(4); // wrapped layout

    RingBuffer<Tracked> copy(ring);
    EXPECT_EQ(values(copy), (std::vector<int>{1, 2, 3, 4}));

    RingBuffer<Tracked> assigned;
    assigned.emplace_back(9);
    assigned = ring;
    EXPECT_EQ(values(assigned), values(ring));
    EXPECT_TRUE(assigned == ring);

    RingBuffer<Tracked> moved(std::move(copy));
    EXPECT_EQ(values(moved), (std::vector<int>{1, 2, 3, 4}));
    EXPECT_EQ(copy.capacity(), 0U); // NOLINT(bugprone-use-after-move)

    assigned = std::move(moved);
    EXPECT_EQ(values(assigned), (std::vector<int>{1, 2, 3, 4}));

    swap(assigned, ring);
    EXPECT_EQ(values(ring), (std::vector<int>{1, 2, 3, 4}));
}

TEST_F(RingBufferTest, IteratorsAreRandomAccess) {
    RingBuffer<int> ring;
    ring.reserve(8);
    for (int i = 0; i < 6; ++i) {
        ring.push_back(i);
    }
    ring.pop_front();
    ring.pop_front();
    ring.push_back(6);
    ring.push_back(7);
    ring.push_back(8); // wraps

    auto it = ring.begin();
    EXPECT_EQ(*it, 2);
    EXPECT_EQ(it[3], 5);
    EXPECT_EQ(*(it + 5), 7);
    EXPECT_EQ(ring.end() - ring.begin(), 7);
    EXPECT_TRUE(it < ring.end());
    *it = 20;
    EXPECT_EQ(ring.front(), 20);

    RingBuffer<int>::const_iterator cit = it; // iterator -> const_iterator
    EXPECT_EQ(cit, ring.cbegin());

    std::sort(ring.begin(), ring.end(), std::greater<>{});
    EXPECT_EQ(values(ring), (std::vector<int>{20, 8, 7, 6, 5, 4, 3}));
    const std::vector<int> reversed(ring.rbegin(), ring.rend());
    EXPECT_EQ(reversed, (std::vector<int>{3, 4, 5, 6, 7, 8, 20}));
}

TEST_F(RingBufferTest, GrowthIsStrongWhenACopyThrows) {
    RingBuffer<ThrowingMoveTracked> ring;
    ring.reserve(2);
    ring.emplace_back(1);
    ring.emplace_back(2);
    const int moves_before = ThrowingMoveTracked::counters.moved;
    ThrowingMoveTracked::counters.throw_after = 1;
    EXPECT_THROW(ring.emplace_back(3), std::runtime_error);
    ThrowingMoveTracked::counters.throw_after = -1;
    EXPECT_EQ(ThrowingMoveTracked::counters.moved, moves_before); // copied, never moved
    EXPECT_EQ(values(ring), (std::vector<int>{1, 2}));
    EXPECT_EQ(ring.capacity(), 2U);
    EXPECT_EQ(ThrowingMoveTracked::counters.alive, 2);
}

TEST_F(RingBufferTest, MatchesDequeUnderRandomOperations) {
    std::mt19937 rng(12345);
    RingBuffer<Tracked> ring;
    std::deque<int> model;
    for (int step = 0; step < 20000; ++step) {
        switch (rng() % 6) {
        case 0:
        case 1:
            ring.emplace_back(step);
            model.push_back(step);
            break;
        case 2:
            ring.emplace_front(step);
            model.push_front(step);
            break;
        case 3:
            if (!model.empty()) {
                ring.pop_front();
                model.pop_front();
            }
            break;
        case 4:
            if (!model.empty()) {
                ring.pop_back();
                model.pop_back();
            }
            break;
        default:
            if (step % 1000 == 0) {
                ring.shrink_to_fit();
            }
            break;
        }
        ASSERT_EQ(ring.size(), model.size());
        if (!model.empty()) {
            ASSERT_EQ(ring.front().value(), model.front());
            ASSERT_EQ(ring.back().value(), model.back());
        }
    }
    EXPECT_EQ(values(ring), std::vector<int>(model.begin(), model.end()));
}

#if DEGITX_ASSERTS_ENABLED
TEST(RingBufferDeathTest, AccessOnEmptyIsAsserted) {
    RingBuffer<int> ring;
    EXPECT_DEATH_IF_SUPPORTED(ring.pop_front(), "size_ > 0");
    EXPECT_DEATH_IF_SUPPORTED(ring.pop_back(), "size_ > 0");
    EXPECT_DEATH_IF_SUPPORTED(static_cast<void>(ring.front()), "index < size_");
    ring.push_back(1);
    EXPECT_DEATH_IF_SUPPORTED(static_cast<void>(ring[1]), "index < size_");
}
#endif

} // namespace
} // namespace degitx
