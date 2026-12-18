#include <degitx/core/hash_map.hpp>
#include <degitx/core/random.hpp>
#include <degitx/core/slot_map.hpp>

#include <gtest/gtest.h>
#include <support/tracked.hpp>

#include <algorithm>
#include <cstdint>
#include <iterator>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <unordered_map>
#include <vector>

namespace degitx {

namespace detail {
struct SlotMapTestAccess {
    template <class Map>
    static auto& generations(Map& map) {
        return map.generations_;
    }
};
} // namespace detail

namespace {

using test::ThrowingMoveTracked;
using test::Tracked;

class SlotMapTest : public ::testing::Test {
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

TEST_F(SlotMapTest, InsertGetErase) {
    SlotMap<std::string> map;
    EXPECT_TRUE(map.empty());
    const auto a = map.insert("a");
    const auto b = map.emplace(3, 'b');
    EXPECT_EQ(map.size(), 2U);
    EXPECT_FALSE(a.is_null());
    EXPECT_NE(a, b);
    EXPECT_EQ(map[a], "a");
    EXPECT_EQ(*map.get(b), "bbb");
    EXPECT_TRUE(map.contains(a));
    EXPECT_TRUE(map.erase(a));
    EXPECT_FALSE(map.erase(a));
    EXPECT_FALSE(map.contains(a));
    EXPECT_EQ(map.get(a), nullptr);
    EXPECT_EQ(map.size(), 1U);
    EXPECT_EQ(map.get(SlotMap<std::string>::Key{}), nullptr); // null key
}

TEST_F(SlotMapTest, StaleKeyDoesNotSeeTheNewOccupant) {
    SlotMap<int> map;
    const auto old_key = map.insert(1);
    map.erase(old_key);
    const auto new_key = map.insert(2);
    EXPECT_EQ(new_key.index(), old_key.index()); // the slot is reused...
    EXPECT_NE(new_key.generation(), old_key.generation());
    EXPECT_EQ(map.get(old_key), nullptr); // ...but the old key does not match
    EXPECT_EQ(map[new_key], 2);
}

TEST_F(SlotMapTest, KeysSurviveGrowthAndRoundTripThroughBits) {
    SlotMap<Tracked> map;
    std::vector<SlotMap<Tracked>::Key> keys;
    for (int i = 0; i < 100; ++i) {
        keys.push_back(map.emplace(i));
    }
    EXPECT_GE(map.capacity(), 100U);
    for (int i = 0; i < 100; ++i) {
        EXPECT_EQ(map[keys[static_cast<std::size_t>(i)]].value(), i);
        const auto restored =
            SlotMap<Tracked>::Key::from_bits(keys[static_cast<std::size_t>(i)].to_bits());
        EXPECT_EQ(restored, keys[static_cast<std::size_t>(i)]);
    }
}

TEST_F(SlotMapTest, IterationVisitsLiveObjectsWithTheirKeys) {
    SlotMap<int> map;
    std::vector<SlotMap<int>::Key> keys;
    for (int i = 0; i < 10; ++i) {
        keys.push_back(map.insert(i));
    }
    map.erase(keys[3]);
    map.erase(keys[0]);
    std::vector<int> seen;
    for (auto it = map.begin(); it != map.end(); ++it) {
        seen.push_back(*it);
        EXPECT_EQ(map.get(it.key()), &*it);
    }
    EXPECT_EQ(seen, (std::vector<int>{1, 2, 4, 5, 6, 7, 8, 9}));
    int sum = 0;
    for (const int value : std::as_const(map)) {
        sum += value;
    }
    EXPECT_EQ(sum, 42);
    // erase(iterator) continues with the next object.
    for (auto it = map.begin(); it != map.end();) {
        it = (*it % 2 == 0) ? map.erase(it) : std::next(it);
    }
    seen.assign(map.begin(), map.end());
    EXPECT_EQ(seen, (std::vector<int>{1, 5, 7, 9}));
}

TEST_F(SlotMapTest, EraseIfTakeAndClear) {
    SlotMap<std::unique_ptr<int>> map;
    const auto a = map.emplace(std::make_unique<int>(1));
    const auto b = map.emplace(std::make_unique<int>(2));
    const auto c = map.emplace(std::make_unique<int>(3));
    EXPECT_EQ(map.erase_if([](const std::unique_ptr<int>& p) { return *p == 2; }), 1U);
    EXPECT_FALSE(map.contains(b));
    std::optional<std::unique_ptr<int>> taken = map.take(a);
    ASSERT_TRUE(taken.has_value());
    EXPECT_EQ(**taken, 1);
    EXPECT_FALSE(map.take(a).has_value());
    map.clear();
    EXPECT_TRUE(map.empty());
    EXPECT_FALSE(map.contains(c)); // clear() invalidates every key
    const auto d = map.emplace(std::make_unique<int>(4));
    EXPECT_FALSE(map.contains(c));
    EXPECT_EQ(*map[d], 4);
}

TEST_F(SlotMapTest, CopyKeepsKeysMoveTransfers) {
    SlotMap<Tracked> map;
    const auto a = map.emplace(1);
    const auto b = map.emplace(2);
    map.erase(a);
    const SlotMap<Tracked> copy = map;
    EXPECT_EQ(copy.size(), 1U);
    EXPECT_EQ(copy[b].value(), 2);
    EXPECT_FALSE(copy.contains(a));
    SlotMap<Tracked> moved = std::move(map);
    EXPECT_EQ(moved[b].value(), 2);
    EXPECT_TRUE(map.empty()); // NOLINT(bugprone-use-after-move): moved-from is empty
    const auto c = map.emplace(3);
    EXPECT_EQ(map[c].value(), 3);
    SlotMap<Tracked> assigned;
    assigned = copy;
    EXPECT_EQ(assigned[b].value(), 2);
    // The copy has room for a slot of its own after its free slots.
    SlotMap<Tracked> copy2 = copy;
    const auto d = copy2.emplace(4);
    const auto e = copy2.emplace(5);
    EXPECT_EQ(copy2[d].value(), 4);
    EXPECT_EQ(copy2[e].value(), 5);
    EXPECT_EQ(copy2[b].value(), 2);
}

TEST_F(SlotMapTest, GrowthIsStronglyExceptionSafe) {
    SlotMap<ThrowingMoveTracked> map;
    std::vector<SlotMap<ThrowingMoveTracked>::Key> keys;
    for (int i = 0; i < 8; ++i) {
        keys.push_back(map.emplace(i));
    }
    ASSERT_EQ(map.size(), map.capacity());         // the next emplace grows
    ThrowingMoveTracked::counters.throw_after = 3; // a copy during growth throws
    EXPECT_THROW(map.emplace(ThrowingMoveTracked(99)), std::runtime_error);
    ThrowingMoveTracked::counters.throw_after = -1;
    EXPECT_EQ(map.size(), 8U);
    for (int i = 0; i < 8; ++i) {
        EXPECT_EQ(map[keys[static_cast<std::size_t>(i)]].value(), i);
    }
    const auto added = map.emplace(8);
    EXPECT_EQ(map[added].value(), 8);
}

TEST_F(SlotMapTest, EmplaceArgumentMayReferToAnObjectThatMoves) {
    SlotMap<std::string> map;
    std::vector<SlotMap<std::string>::Key> keys;
    for (int i = 0; i < 8; ++i) {
        keys.push_back(map.insert(std::string(40, static_cast<char>('a' + i))));
    }
    const auto copy = map.insert(map[keys[0]]); // grows while copying from an element
    EXPECT_EQ(map[copy], std::string(40, 'a'));
}

TEST_F(SlotMapTest, GenerationWrapRetiresTheSlot) {
    SlotMap<int> map;
    const auto first = map.insert(1);
    // Jump the slot to the last generations instead of 2^31 erase/insert rounds.
    detail::SlotMapTestAccess::generations(map)[first.index()] = 0xfffffffdU;
    const auto late =
        SlotMap<int>::Key::from_bits((std::uint64_t{0xfffffffdU} << 32) | first.index());
    ASSERT_TRUE(map.contains(late));
    ASSERT_FALSE(map.contains(first));
    map.erase(late);
    const auto last = map.insert(2); // reuses the slot with the last live generation
    ASSERT_EQ(last.index(), first.index());
    ASSERT_EQ(last.generation(), 0xffffffffU);
    map.erase(last); // the generation wraps to 0: the slot is retired, not reused
    const auto next = map.insert(3);
    EXPECT_NE(next.index(), first.index());
    for (const auto key : {first, late, last}) {
        EXPECT_FALSE(map.contains(key));
    }
    EXPECT_EQ(map.size(), 1U);
    EXPECT_EQ(std::distance(map.begin(), map.end()), 1);
    map.clear(); // clear() does not bring the retired slot back either
    const auto after_clear = map.insert(4);
    EXPECT_NE(after_clear.index(), first.index());
}

TEST_F(SlotMapTest, StaleKeysAreDistinctFromLiveOnes) {
    // Differential test against a hash map of key -> value.
    SlotMap<int> map;
    std::unordered_map<std::uint64_t, int> model;
    std::vector<SlotMap<int>::Key> stale;
    Xoshiro256PlusPlus rng(3);
    for (int step = 0; step < 20000; ++step) {
        if (model.empty() || bernoulli(rng, 0.55)) {
            const int value = step;
            const auto key = map.insert(value);
            ASSERT_FALSE(model.contains(key.to_bits()));
            model[key.to_bits()] = value;
        } else {
            auto it = model.begin();
            std::advance(it, static_cast<std::ptrdiff_t>(uniform_below(rng, model.size())));
            const auto key = SlotMap<int>::Key::from_bits(it->first);
            ASSERT_TRUE(map.erase(key));
            stale.push_back(key);
            model.erase(it);
        }
        ASSERT_EQ(map.size(), model.size());
    }
    for (const auto& [bits, value] : model) {
        ASSERT_EQ(map[SlotMap<int>::Key::from_bits(bits)], value);
    }
    for (const auto key : stale) {
        ASSERT_FALSE(map.contains(key));
    }
}

TEST_F(SlotMapTest, KeysOfDifferentTagsAreDifferentTypes) {
    struct ConnectionTag {};
    static_assert(!std::is_same_v<SlotMap<int>::Key, SlotMap<int, ConnectionTag>::Key>);
    HashMap<SlotMap<int>::Key, int> index;
    SlotMap<int> map;
    const auto key = map.insert(5);
    index[key] = 7;
    EXPECT_EQ(*index.get(key), 7);
}

TEST(SlotMapDeathTest, StaleKeyWithSubscriptIsChecked) {
    SlotMap<int> map;
    const auto key = map.insert(1);
    map.erase(key);
    EXPECT_DEATH_IF_SUPPORTED(static_cast<void>(map[key]), "stale or null key");
    EXPECT_DEATH_IF_SUPPORTED(static_cast<void>(map[SlotMap<int>::Key{}]), "stale or null key");
}

} // namespace
} // namespace degitx
