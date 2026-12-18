#include <degitx/core/lru_cache.hpp>
#include <degitx/core/random.hpp>

#include <gtest/gtest.h>

#include <cstdint>
#include <list>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace degitx {
namespace {

std::vector<int> keys_by_recency(const LruCache<int, int>& cache) {
    std::vector<int> out;
    cache.for_each([&out](const int& key, const int&) { out.push_back(key); });
    return out;
}

TEST(LruCacheTest, EvictsTheLeastRecentlyUsed) {
    LruCache<int, int> cache(3);
    cache.put(1, 10);
    cache.put(2, 20);
    cache.put(3, 30);
    EXPECT_EQ(keys_by_recency(cache), (std::vector<int>{3, 2, 1}));
    EXPECT_EQ(*cache.get(1), 10); // 1 becomes the most recent
    cache.put(4, 40);             // evicts 2
    EXPECT_EQ(keys_by_recency(cache), (std::vector<int>{4, 1, 3}));
    EXPECT_FALSE(cache.contains(2));
    EXPECT_EQ(cache.get(2), nullptr);
    EXPECT_EQ(cache.size(), 3U);
    EXPECT_EQ(cache.lru_key(), 3);
    EXPECT_EQ(cache.mru_key(), 4);
}

TEST(LruCacheTest, PeekDoesNotChangeTheOrderPutAssigns) {
    LruCache<int, int> cache(2);
    cache.put(1, 10);
    cache.put(2, 20);
    EXPECT_EQ(*cache.peek(1), 10);
    EXPECT_EQ(cache.lru_key(), 1);
    EXPECT_EQ(cache.put(1, 11), 11); // assigns and promotes
    EXPECT_EQ(cache.size(), 2U);
    EXPECT_EQ(cache.lru_key(), 2);
    EXPECT_EQ(cache.peek(3), nullptr);
}

TEST(LruCacheTest, EraseAndPopLru) {
    LruCache<std::string, std::unique_ptr<int>> cache(4);
    cache.put("a", std::make_unique<int>(1));
    cache.put("b", std::make_unique<int>(2));
    cache.put("c", std::make_unique<int>(3));
    EXPECT_TRUE(cache.erase("b"));
    EXPECT_FALSE(cache.erase(std::string_view("b")));
    auto lru = cache.pop_lru();
    ASSERT_TRUE(lru.has_value());
    EXPECT_EQ(lru->first, "a");
    EXPECT_EQ(*lru->second, 1);
    EXPECT_EQ(cache.size(), 1U);
    EXPECT_EQ(**cache.get("c"), 3);
    cache.clear();
    EXPECT_TRUE(cache.empty());
    EXPECT_FALSE(cache.pop_lru().has_value());
    cache.put("d", std::make_unique<int>(4));
    EXPECT_EQ(cache.lru_key(), "d");
}

TEST(LruCacheTest, SetCapacityEvictsWhatNoLongerFits) {
    LruCache<int, int> cache(5);
    for (int i = 0; i < 5; ++i) {
        cache.put(i, i);
    }
    cache.set_capacity(2);
    EXPECT_EQ(keys_by_recency(cache), (std::vector<int>{4, 3}));
    cache.set_capacity(3);
    cache.put(9, 9);
    EXPECT_EQ(keys_by_recency(cache), (std::vector<int>{9, 4, 3}));
}

TEST(LruCacheTest, CapacityOfOne) {
    LruCache<int, int> cache(1);
    cache.put(1, 1);
    cache.put(2, 2);
    EXPECT_EQ(keys_by_recency(cache), (std::vector<int>{2}));
    EXPECT_EQ(*cache.get(2), 2);
}

// Against a list + map model of the same policy.
TEST(LruCacheTest, MatchesAModelUnderRandomOperations) {
    constexpr std::size_t kCapacity = 50;
    LruCache<int, int> cache(kCapacity);
    std::list<std::pair<int, int>> order; // most recent first
    std::unordered_map<int, std::list<std::pair<int, int>>::iterator> where;
    Xoshiro256PlusPlus rng(13);
    for (int step = 0; step < 50000; ++step) {
        const auto key = static_cast<int>(uniform_below(rng, 120));
        const std::uint64_t op = uniform_below(rng, 10);
        if (op < 5) {
            cache.put(key, step);
            if (auto it = where.find(key); it != where.end()) {
                order.erase(it->second);
            }
            order.emplace_front(key, step);
            where[key] = order.begin();
            if (order.size() > kCapacity) {
                where.erase(order.back().first);
                order.pop_back();
            }
        } else if (op < 8) {
            const int* value = cache.get(key);
            const auto it = where.find(key);
            ASSERT_EQ(value != nullptr, it != where.end());
            if (value != nullptr) {
                ASSERT_EQ(*value, it->second->second);
                order.splice(order.begin(), order, it->second);
            }
        } else {
            const auto it = where.find(key);
            ASSERT_EQ(cache.erase(key), it != where.end());
            if (it != where.end()) {
                order.erase(it->second);
                where.erase(it);
            }
        }
        ASSERT_EQ(cache.size(), order.size());
    }
    std::vector<int> expected;
    for (const auto& [key, value] : order) {
        expected.push_back(key);
    }
    EXPECT_EQ(keys_by_recency(cache), expected);
}

TEST(LruCacheDeathTest, ZeroCapacityIsChecked) {
    EXPECT_DEATH_IF_SUPPORTED((LruCache<int, int>(0)), "capacity");
}

} // namespace
} // namespace degitx
