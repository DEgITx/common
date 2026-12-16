#include <degitx/core/small_vector.hpp>

#include <gtest/gtest.h>
#include <support/tracked.hpp>

#include <compare>
#include <cstdint>
#include <iterator>
#include <memory>
#include <span>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#if defined(_MSC_VER) && !defined(__clang__)
#pragma warning(disable : 4324) // padding from alignas is the point of the over-aligned test
#endif

namespace degitx {
namespace {

using test::ThrowingMoveTracked;
using test::Tracked;

template <class T, std::size_t N>
std::vector<int> values(const SmallVector<T, N>& v) {
    std::vector<int> out;
    for (const auto& e : v) {
        if constexpr (std::is_same_v<T, int>) {
            out.push_back(e);
        } else {
            out.push_back(e.value());
        }
    }
    return out;
}

class SmallVectorTest : public ::testing::Test {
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

// --- Construction and storage --------------------------------------------------------------

TEST_F(SmallVectorTest, DefaultIsEmptyAndInline) {
    const SmallVector<int, 4> v;
    EXPECT_TRUE(v.empty());
    EXPECT_EQ(v.size(), 0U);
    EXPECT_EQ(v.capacity(), 4U);
    EXPECT_TRUE(v.is_inline());
    EXPECT_EQ(v.begin(), v.end());
    EXPECT_EQ((SmallVector<int, 4>::inline_capacity()), 4U);
}

TEST_F(SmallVectorTest, StaysInlineUpToNThenMovesToHeap) {
    SmallVector<int, 4> v;
    for (int i = 0; i < 4; ++i) {
        v.push_back(i);
    }
    EXPECT_TRUE(v.is_inline());
    v.push_back(4);
    EXPECT_FALSE(v.is_inline());
    EXPECT_GE(v.capacity(), 8U);
    EXPECT_EQ(values(v), (std::vector<int>{0, 1, 2, 3, 4}));
}

TEST_F(SmallVectorTest, Constructors) {
    const SmallVector<int, 2> counted(3);
    EXPECT_EQ(values(counted), (std::vector<int>{0, 0, 0}));

    const SmallVector<int, 2> filled(3, 7);
    EXPECT_EQ(values(filled), (std::vector<int>{7, 7, 7}));

    const SmallVector<int, 4> list{1, 2, 3};
    EXPECT_EQ(values(list), (std::vector<int>{1, 2, 3}));

    const std::vector<int> source{4, 5, 6, 7, 8};
    const SmallVector<int, 2> ranged(source.begin(), source.end());
    EXPECT_EQ(values(ranged), source);

    std::istringstream input("9 10 11");
    const SmallVector<int, 2> streamed(std::istream_iterator<int>{input},
                                       std::istream_iterator<int>{});
    EXPECT_EQ(values(streamed), (std::vector<int>{9, 10, 11}));
}

TEST_F(SmallVectorTest, ConvertsToSpan) {
    SmallVector<int, 4> v{1, 2, 3};
    const std::span<const int> view = v;
    EXPECT_EQ(view.size(), 3U);
    EXPECT_EQ(view.data(), v.data());
}

TEST_F(SmallVectorTest, OverAlignedElements) {
    struct alignas(64) Wide {
        int value = 0;
    };
    SmallVector<Wide, 2> v(2);
    EXPECT_EQ(reinterpret_cast<std::uintptr_t>(v.data()) % 64, 0U);
    v.resize(5);
    EXPECT_FALSE(v.is_inline());
    EXPECT_EQ(reinterpret_cast<std::uintptr_t>(v.data()) % 64, 0U);
}

// --- Copy and move -------------------------------------------------------------------------

TEST_F(SmallVectorTest, CopyInlineAndHeap) {
    SmallVector<Tracked, 2> inline_vector;
    inline_vector.emplace_back(1);
    SmallVector<Tracked, 2> heap_vector;
    for (int i = 0; i < 5; ++i) {
        heap_vector.emplace_back(i);
    }

    const SmallVector<Tracked, 2> a(inline_vector);
    const SmallVector<Tracked, 2> b(heap_vector);
    EXPECT_EQ(values(a), (std::vector<int>{1}));
    EXPECT_EQ(values(b), (std::vector<int>{0, 1, 2, 3, 4}));

    SmallVector<Tracked, 2> c;
    c = heap_vector;
    EXPECT_EQ(values(c), values(heap_vector));
    c = inline_vector; // shrinks, keeps the heap block
    EXPECT_EQ(values(c), (std::vector<int>{1}));

    auto& self = c;
    c = self;
    EXPECT_EQ(values(c), (std::vector<int>{1}));
}

TEST_F(SmallVectorTest, MoveFromHeapStealsTheBlock) {
    SmallVector<Tracked, 2> source;
    for (int i = 0; i < 5; ++i) {
        source.emplace_back(i);
    }
    const Tracked* block = source.data();
    const int moves_before = Tracked::counters.moved;

    SmallVector<Tracked, 2> target(std::move(source));
    EXPECT_EQ(target.data(), block);
    EXPECT_EQ(Tracked::counters.moved, moves_before);
    EXPECT_EQ(values(target), (std::vector<int>{0, 1, 2, 3, 4}));
    EXPECT_TRUE(source.empty()); // NOLINT(bugprone-use-after-move): moved-from state is specified
    EXPECT_TRUE(source.is_inline());

    SmallVector<Tracked, 2> assigned;
    assigned.emplace_back(9);
    assigned = std::move(target);
    EXPECT_EQ(assigned.data(), block);
    EXPECT_TRUE(target.empty()); // NOLINT(bugprone-use-after-move)
}

TEST_F(SmallVectorTest, MoveFromInlineMovesElements) {
    SmallVector<Tracked, 4> source;
    source.emplace_back(1);
    source.emplace_back(2);

    SmallVector<Tracked, 4> target(std::move(source));
    EXPECT_TRUE(target.is_inline());
    EXPECT_EQ(values(target), (std::vector<int>{1, 2}));
    EXPECT_TRUE(source.empty()); // NOLINT(bugprone-use-after-move)

    // Into a heap-backed vector: the block is kept and reused.
    SmallVector<Tracked, 4> heap;
    for (int i = 0; i < 6; ++i) {
        heap.emplace_back(i);
    }
    heap = std::move(target);
    EXPECT_FALSE(heap.is_inline());
    EXPECT_EQ(values(heap), (std::vector<int>{1, 2}));

    auto& self = heap;
    heap = std::move(self);
    EXPECT_EQ(values(heap), (std::vector<int>{1, 2}));
}

TEST_F(SmallVectorTest, MoveAssignmentNeedsNoElementAssignment) {
    struct Constant {
        const int value;
    };
    SmallVector<Constant, 2> a;
    a.emplace_back(1);
    SmallVector<Constant, 2> b;
    b.emplace_back(2);
    b.emplace_back(3);
    a = std::move(b);
    ASSERT_EQ(a.size(), 2U);
    EXPECT_EQ(a[1].value, 3);
}

TEST_F(SmallVectorTest, SwapAllStorageCombinations) {
    const auto make = [](int count, int base) {
        SmallVector<Tracked, 3> v;
        for (int i = 0; i < count; ++i) {
            v.emplace_back(base + i);
        }
        return v;
    };
    for (const int left : {1, 5}) {
        for (const int right : {2, 6}) {
            auto a = make(left, 100);
            auto b = make(right, 200);
            const auto a_values = values(a);
            const auto b_values = values(b);
            swap(a, b);
            EXPECT_EQ(values(a), b_values);
            EXPECT_EQ(values(b), a_values);
        }
    }
}

TEST_F(SmallVectorTest, MoveOnlyElements) {
    SmallVector<std::unique_ptr<int>, 2> v;
    for (int i = 0; i < 5; ++i) {
        v.push_back(std::make_unique<int>(i));
    }
    v.insert(v.begin() + 1, std::make_unique<int>(10));
    v.erase(v.begin());
    ASSERT_EQ(v.size(), 5U);
    EXPECT_EQ(*v[0], 10);
    EXPECT_EQ(*v[4], 4);

    auto moved = std::move(v);
    EXPECT_EQ(*moved.back(), 4);
    moved.resize(1);
    moved.shrink_to_fit();
    EXPECT_TRUE(moved.is_inline());
    EXPECT_EQ(*moved.front(), 10);
}

// --- Modifiers -----------------------------------------------------------------------------

TEST_F(SmallVectorTest, PushBackOfOwnElementDuringGrowth) {
    SmallVector<std::string, 2> v{"first-long-enough-to-allocate", "second"};
    v.push_back(v[0]); // reallocates while the argument refers into the old block
    v.emplace_back(v.back());
    EXPECT_EQ(v[2], "first-long-enough-to-allocate");
    EXPECT_EQ(v[3], "first-long-enough-to-allocate");
}

TEST_F(SmallVectorTest, EmplaceInTheMiddle) {
    SmallVector<Tracked, 8> v;
    for (int i = 0; i < 4; ++i) {
        v.emplace_back(i);
    }
    auto it = v.emplace(v.begin() + 1, 10);
    EXPECT_EQ(it, v.begin() + 1);
    EXPECT_EQ(values(v), (std::vector<int>{0, 10, 1, 2, 3}));

    it = v.insert(v.end(), Tracked{20});
    EXPECT_EQ(it, v.end() - 1);
    it = v.insert(v.begin(), v.back()); // the argument is an element that shifts
    EXPECT_EQ(it, v.begin());
    EXPECT_EQ(values(v), (std::vector<int>{20, 0, 10, 1, 2, 3, 20}));
}

TEST_F(SmallVectorTest, EmplaceInTheMiddleWhenFull) {
    SmallVector<Tracked, 3> v;
    for (int i = 0; i < 3; ++i) {
        v.emplace_back(i);
    }
    const auto it = v.insert(v.begin() + 1, v[2]); // full: grows, argument refers to old block
    EXPECT_EQ(it, v.begin() + 1);
    EXPECT_FALSE(v.is_inline());
    EXPECT_EQ(values(v), (std::vector<int>{0, 2, 1, 2}));
}

TEST_F(SmallVectorTest, InsertCountAndRanges) {
    SmallVector<int, 4> v{1, 2, 3};
    v.insert(v.begin() + 1, 2, v[2]); // aliasing value, no growth needed? (5 > 4: grows)
    EXPECT_EQ(values(v), (std::vector<int>{1, 3, 3, 2, 3}));
    v.insert(v.end(), 0, 9);
    EXPECT_EQ(v.size(), 5U);

    const std::vector<int> extra{7, 8};
    auto it = v.insert(v.begin(), extra.begin(), extra.end());
    EXPECT_EQ(it, v.begin());
    EXPECT_EQ(values(v), (std::vector<int>{7, 8, 1, 3, 3, 2, 3}));

    std::istringstream input("5 6");
    it = v.insert(v.begin() + 2, std::istream_iterator<int>{input}, std::istream_iterator<int>{});
    EXPECT_EQ(*it, 5);
    EXPECT_EQ(values(v), (std::vector<int>{7, 8, 5, 6, 1, 3, 3, 2, 3}));

    v.insert(v.end(), {0, -1});
    EXPECT_EQ(v.back(), -1);
}

TEST_F(SmallVectorTest, InsertCountWithinCapacityKeepsAliasedValue) {
    SmallVector<Tracked, 8> v;
    v.emplace_back(1);
    v.emplace_back(2);
    v.insert(v.begin(), 3, v[1]);
    EXPECT_EQ(values(v), (std::vector<int>{2, 2, 2, 1, 2}));
}

TEST_F(SmallVectorTest, Erase) {
    SmallVector<Tracked, 4> v;
    for (int i = 0; i < 6; ++i) {
        v.emplace_back(i);
    }
    auto it = v.erase(v.begin() + 1);
    EXPECT_EQ(it->value(), 2);
    it = v.erase(v.begin() + 1, v.begin() + 3);
    EXPECT_EQ(it->value(), 4);
    EXPECT_EQ(values(v), (std::vector<int>{0, 4, 5}));
    it = v.erase(v.begin(), v.begin());
    EXPECT_EQ(it, v.begin());
    it = v.erase(v.end() - 1);
    EXPECT_EQ(it, v.end());
    EXPECT_EQ(values(v), (std::vector<int>{0, 4}));
}

TEST_F(SmallVectorTest, FreeEraseAndEraseIf) {
    SmallVector<int, 4> v{1, 2, 1, 3, 1};
    EXPECT_EQ(erase(v, 1), 3U);
    EXPECT_EQ(values(v), (std::vector<int>{2, 3}));
    EXPECT_EQ(erase_if(v, [](int x) { return x > 2; }), 1U);
    EXPECT_EQ(values(v), (std::vector<int>{2}));
}

TEST_F(SmallVectorTest, ResizeAndAssign) {
    SmallVector<int, 2> v;
    v.resize(3);
    EXPECT_EQ(values(v), (std::vector<int>{0, 0, 0}));
    v.resize(5, 4);
    EXPECT_EQ(values(v), (std::vector<int>{0, 0, 0, 4, 4}));
    v.resize(1);
    EXPECT_EQ(values(v), (std::vector<int>{0}));
    v.resize(4, v[0]);
    EXPECT_EQ(values(v), (std::vector<int>{0, 0, 0, 0}));

    v.assign(2, 9);
    EXPECT_EQ(values(v), (std::vector<int>{9, 9}));
    v.assign(7, v[1]); // grows; the value refers into the vector
    EXPECT_EQ(values(v), (std::vector<int>(7, 9)));
    v.assign({1, 2});
    EXPECT_EQ(values(v), (std::vector<int>{1, 2}));
    const std::vector<int> longer{1, 2, 3, 4, 5, 6, 7, 8, 9, 10};
    v.assign(longer.begin(), longer.end());
    EXPECT_EQ(values(v), longer);
    v = {5};
    EXPECT_EQ(values(v), (std::vector<int>{5}));
}

TEST_F(SmallVectorTest, AssignReusesElementsAndDestroysExtras) {
    SmallVector<Tracked, 4> v;
    for (int i = 0; i < 4; ++i) {
        v.emplace_back(i);
    }
    const std::vector<Tracked> two{Tracked{7}, Tracked{8}};
    const int destroyed_before = Tracked::counters.destroyed;
    v.assign(two.begin(), two.end());
    EXPECT_EQ(values(v), (std::vector<int>{7, 8}));
    EXPECT_EQ(Tracked::counters.destroyed - destroyed_before, 2);
}

TEST_F(SmallVectorTest, ReserveAndShrinkToFit) {
    SmallVector<int, 4> v{1, 2};
    v.reserve(3);
    EXPECT_TRUE(v.is_inline());
    v.reserve(10);
    EXPECT_EQ(v.capacity(), 10U);
    EXPECT_FALSE(v.is_inline());
    v.shrink_to_fit();
    EXPECT_TRUE(v.is_inline());
    EXPECT_EQ(values(v), (std::vector<int>{1, 2}));

    for (int i = 0; i < 20; ++i) {
        v.push_back(i);
    }
    v.resize(6);
    v.shrink_to_fit();
    EXPECT_EQ(v.capacity(), 6U);
    EXPECT_EQ(v.size(), 6U);
}

TEST_F(SmallVectorTest, ClearAndPopBackDestroyElements) {
    SmallVector<Tracked, 2> v;
    for (int i = 0; i < 4; ++i) {
        v.emplace_back(i);
    }
    v.pop_back();
    EXPECT_EQ(Tracked::counters.alive, 3);
    v.clear();
    EXPECT_EQ(Tracked::counters.alive, 0);
    EXPECT_FALSE(v.is_inline()); // capacity is kept
}

TEST_F(SmallVectorTest, Comparison) {
    const SmallVector<int, 2> a{1, 2, 3};
    const SmallVector<int, 2> b{1, 2, 4};
    const SmallVector<int, 2> c{1, 2};
    EXPECT_EQ(a, a);
    EXPECT_NE(a, b);
    EXPECT_TRUE(a < b);
    EXPECT_TRUE(c < a);
    const SmallVector<int, 2> same{1, 2, 3};
    EXPECT_EQ(a <=> same, std::strong_ordering::equal);
}

TEST_F(SmallVectorTest, ReverseIteration) {
    const SmallVector<int, 4> v{1, 2, 3};
    const std::vector<int> reversed(v.rbegin(), v.rend());
    EXPECT_EQ(reversed, (std::vector<int>{3, 2, 1}));
}

// --- Exception safety (regressions of the ii small_vector defects) -------------------------

TEST_F(SmallVectorTest, GrowthCopiesElementsWhoseMoveMayThrow) {
    SmallVector<ThrowingMoveTracked, 2> v;
    v.emplace_back(1);
    v.emplace_back(2);
    const int moves_before = ThrowingMoveTracked::counters.moved;
    v.emplace_back(3); // grows: elements are copied, not moved
    EXPECT_EQ(ThrowingMoveTracked::counters.moved, moves_before);
    EXPECT_EQ(values(v), (std::vector<int>{1, 2, 3}));
}

TEST_F(SmallVectorTest, GrowthIsStrongWhenACopyThrows) {
    SmallVector<ThrowingMoveTracked, 2> v;
    v.emplace_back(1);
    v.emplace_back(2);
    const ThrowingMoveTracked* block = v.data();
    ThrowingMoveTracked::counters.throw_after = 1; // the second relocation copy throws
    EXPECT_THROW(v.emplace_back(3), std::runtime_error);
    ThrowingMoveTracked::counters.throw_after = -1;
    EXPECT_EQ(v.data(), block);
    EXPECT_EQ(values(v), (std::vector<int>{1, 2}));
    EXPECT_EQ(ThrowingMoveTracked::counters.alive, 2); // the new element was destroyed too
}

TEST_F(SmallVectorTest, FailedElementConstructionLeavesVectorUnchanged) {
    SmallVector<Tracked, 2> v;
    v.emplace_back(1);
    v.emplace_back(2);
    const Tracked extra{3};
    Tracked::counters.throw_after = 0;
    EXPECT_THROW(v.push_back(extra), std::runtime_error); // full: throws while growing
    EXPECT_THROW(v.insert(v.begin(), extra), std::runtime_error);
    Tracked::counters.throw_after = -1;
    EXPECT_EQ(values(v), (std::vector<int>{1, 2}));
    EXPECT_TRUE(v.is_inline());
}

TEST_F(SmallVectorTest, CopyConstructionThatThrowsDestroysCopiedElements) {
    SmallVector<Tracked, 2> source;
    for (int i = 0; i < 4; ++i) {
        source.emplace_back(i);
    }
    Tracked::counters.throw_after = 2;
    using Vector = SmallVector<Tracked, 2>;
    EXPECT_THROW(Vector{source}, std::runtime_error);
    Tracked::counters.throw_after = -1;
    EXPECT_EQ(Tracked::counters.alive, 4);
}

TEST(SmallVectorDeathTest, SizeOverflowIsChecked) {
    SmallVector<std::uint64_t, 2> v;
    EXPECT_DEATH_IF_SUPPORTED(v.reserve(v.max_size() + 1), "exceed max_size");
    v.push_back(1);
    EXPECT_DEATH_IF_SUPPORTED(v.resize(v.max_size() + 1), "size overflow");
    EXPECT_DEATH_IF_SUPPORTED(v.insert(v.end(), v.max_size(), 0), "size overflow");
}

#if DEGITX_ASSERTS_ENABLED
TEST(SmallVectorDeathTest, AccessOutOfRangeIsAsserted) {
    SmallVector<int, 2> v{1};
    EXPECT_DEATH_IF_SUPPORTED(static_cast<void>(v[1]), "index < size_");
    v.pop_back();
    EXPECT_DEATH_IF_SUPPORTED(v.pop_back(), "size_ > 0");
    EXPECT_DEATH_IF_SUPPORTED(static_cast<void>(v.back()), "size_ > 0");
}
#endif

} // namespace
} // namespace degitx
