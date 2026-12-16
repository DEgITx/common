#include <degitx/core/arena.hpp>
#include <degitx/core/compiler.hpp>
#include <degitx/core/memory.hpp>

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory_resource>
#include <new>
#include <span>
#include <string>
#include <vector>

#if DEGITX_ASAN_ENABLED
#include <sanitizer/asan_interface.h>
#endif

namespace degitx {
namespace {

// Upstream that counts what it hands out and checks that everything comes back.
class CountingResource final : public std::pmr::memory_resource {
public:
    ~CountingResource() override {
        EXPECT_EQ(outstanding_bytes, 0U);
        EXPECT_EQ(outstanding_blocks, 0);
    }

    std::size_t outstanding_bytes = 0;
    int outstanding_blocks = 0;
    int allocations = 0;

private:
    void* do_allocate(std::size_t bytes, std::size_t alignment) override {
        outstanding_bytes += bytes;
        ++outstanding_blocks;
        ++allocations;
        return std::pmr::new_delete_resource()->allocate(bytes, alignment);
    }
    void do_deallocate(void* p, std::size_t bytes, std::size_t alignment) override {
        outstanding_bytes -= bytes;
        --outstanding_blocks;
        std::pmr::new_delete_resource()->deallocate(p, bytes, alignment);
    }
    [[nodiscard]] bool do_is_equal(const std::pmr::memory_resource& other) const noexcept override {
        return this == &other;
    }
};

bool inside(const void* p, std::size_t size, const std::byte* begin, const std::byte* end) {
    const auto* b = static_cast<const std::byte*>(p);
    return b >= begin && b + size <= end;
}

TEST(MonotonicArenaTest, AlignsAddressesInAMisalignedBuffer) {
    // Regression (dx LinearArena): the offset was aligned, not the address.
    alignas(64) std::byte storage[1024];
    std::byte* const begin = storage + 3;
    std::byte* const end = storage + sizeof(storage);
    MonotonicArena arena(std::span<std::byte>(begin, end), std::pmr::null_memory_resource());

    for (const std::size_t alignment : {1U, 2U, 8U, 16U, 64U}) {
        void* p = arena.allocate(5, alignment);
        EXPECT_TRUE(is_aligned(p, alignment)) << alignment;
        EXPECT_TRUE(inside(p, 5, begin, end));
    }
    EXPECT_EQ(arena.capacity(), sizeof(storage) - 3);
}

TEST(MonotonicArenaTest, AllocationsDoNotOverlapAndCountUsage) {
    MonotonicArena arena(256);
    auto* a = static_cast<std::byte*>(arena.allocate(10, 1));
    auto* b = static_cast<std::byte*>(arena.allocate(10, 1));
    EXPECT_EQ(b, a + 10);
    EXPECT_EQ(arena.used(), 20U);
    auto* c = static_cast<std::byte*>(arena.allocate(8, 8));
    EXPECT_TRUE(is_aligned(c, 8));
    EXPECT_GE(c, b + 10);
    arena.deallocate(c, 8, 8); // no-op
    EXPECT_GE(arena.used(), 28U);
}

TEST(MonotonicArenaTest, ZeroSizedRequestsGetDistinctPointers) {
    MonotonicArena arena;
    void* a = arena.allocate(0, 1);
    void* b = arena.allocate(0, 1);
    EXPECT_NE(a, nullptr);
    EXPECT_NE(a, b);
}

TEST(MonotonicArenaTest, GrowsFromUpstreamAndReturnsEverything) {
    CountingResource upstream;
    {
        MonotonicArena arena(128, &upstream);
        EXPECT_EQ(upstream.allocations, 0); // nothing until the first request
        for (int i = 0; i < 100; ++i) {
            static_cast<void>(arena.allocate(40, 8));
        }
        EXPECT_GT(upstream.allocations, 1);
        EXPECT_GE(arena.capacity(), 4000U);
        // Geometric growth: far fewer blocks than requests.
        EXPECT_LT(upstream.allocations, 10);
    }
    EXPECT_EQ(upstream.outstanding_blocks, 0);
}

TEST(MonotonicArenaTest, LargeAndOverAlignedRequests) {
    CountingResource upstream;
    MonotonicArena arena(128, &upstream);
    void* big = arena.allocate(100000, 8);
    std::memset(big, 0xAB, 100000);
    void* page = arena.allocate(10, 4096);
    EXPECT_TRUE(is_aligned(page, 4096));
    void* small = arena.allocate(16, 16);
    EXPECT_TRUE(is_aligned(small, 16));
}

TEST(MonotonicArenaTest, RewindReusesMemory) {
    MonotonicArena arena(256);
    static_cast<void>(arena.allocate(16, 8));
    const MonotonicArena::Marker marker = arena.marker();
    const std::size_t used = arena.used();
    void* first = arena.allocate(32, 8);
    static_cast<void>(arena.allocate(64, 8));
    arena.rewind(marker);
    EXPECT_EQ(arena.used(), used);
    EXPECT_EQ(arena.allocate(32, 8), first);
}

TEST(MonotonicArenaTest, RewindAcrossBlocksKeepsThemForReuse) {
    CountingResource upstream;
    MonotonicArena arena(128, &upstream);
    std::vector<void*> first_round;
    for (int round = 0; round < 3; ++round) {
        const int before = upstream.allocations;
        std::vector<void*> pointers;
        for (int i = 0; i < 50; ++i) {
            pointers.push_back(arena.allocate(24, 8));
        }
        if (round == 0) {
            first_round = pointers;
        } else {
            EXPECT_EQ(upstream.allocations, before) << "round " << round << " allocated";
            EXPECT_EQ(pointers, first_round); // same addresses again
        }
        arena.reset();
        EXPECT_EQ(arena.used(), 0U);
    }
    arena.release();
    EXPECT_EQ(upstream.outstanding_blocks, 0);
    EXPECT_EQ(arena.capacity(), 0U);
}

TEST(MonotonicArenaTest, SpareBlockTooSmallIsSkippedNotLost) {
    CountingResource upstream;
    MonotonicArena arena(128, &upstream);
    static_cast<void>(arena.allocate(100, 8)); // block 1
    static_cast<void>(arena.allocate(100, 8)); // block 2 (spare after reset)
    arena.reset();
    static_cast<void>(arena.allocate(100, 8));
    void* big = arena.allocate(5000, 8); // does not fit the spare block: a new one goes before it
    EXPECT_NE(big, nullptr);
    void* next = arena.allocate(100, 8);
    EXPECT_NE(next, nullptr);
    arena.release();
    EXPECT_EQ(upstream.outstanding_blocks, 0);
}

TEST(MonotonicArenaTest, NestedScopes) {
    MonotonicArena arena;
    static_cast<void>(arena.allocate(8, 8));
    const std::size_t outer_used = arena.used();
    {
        const ArenaScope outer(arena);
        static_cast<void>(arena.allocate(100, 8));
        const std::size_t inner_used = arena.used();
        {
            const ArenaScope inner(arena);
            static_cast<void>(arena.allocate(1000, 8));
        }
        EXPECT_EQ(arena.used(), inner_used);
    }
    EXPECT_EQ(arena.used(), outer_used);
}

TEST(MonotonicArenaTest, WorksWithPmrContainers) {
    MonotonicArena arena;
    const ArenaScope scope(arena);
    std::pmr::vector<std::pmr::string> parts(&arena);
    for (int i = 0; i < 100; ++i) {
        parts.emplace_back(std::to_string(i) + " is a string long enough to need the heap");
    }
    EXPECT_EQ(parts[42].substr(0, 2), "42");
    EXPECT_EQ(parts.get_allocator().resource(), &arena);
    EXPECT_TRUE(arena.is_equal(arena));
    MonotonicArena other;
    EXPECT_FALSE(arena.is_equal(other));
}

TEST(MonotonicArenaTest, FixedCapacityThrowsWhenExhausted) {
    std::byte storage[256];
    MonotonicArena arena(storage, std::pmr::null_memory_resource());
    static_cast<void>(arena.allocate(200, 1));
    EXPECT_THROW(static_cast<void>(arena.allocate(100, 1)), std::bad_alloc);
    arena.reset();
    EXPECT_NO_THROW(static_cast<void>(arena.allocate(256, 1)));
}

TEST(MonotonicArenaTest, ReleaseKeepsTheCallerBuffer) {
    CountingResource upstream;
    std::byte storage[64];
    MonotonicArena arena(storage, &upstream);
    static_cast<void>(arena.allocate(1000, 8));
    EXPECT_EQ(upstream.outstanding_blocks, 1);
    arena.release();
    EXPECT_EQ(upstream.outstanding_blocks, 0);
    EXPECT_EQ(arena.capacity(), sizeof(storage));
    void* p = arena.allocate(8, 1);
    EXPECT_TRUE(inside(p, 8, storage, storage + sizeof(storage)));
}

TEST(MonotonicArenaDeathTest, UnrepresentableRequestIsChecked) {
    MonotonicArena arena;
    // Not SIZE_MAX - x: GCC then rejects the constant as larger than any object at compile time.
    EXPECT_DEATH_IF_SUPPORTED(static_cast<void>(arena.allocate(SIZE_MAX / 2, 8)), "too large");
}

#if DEGITX_ASAN_ENABLED
TEST(MonotonicArenaTest, FreedMemoryIsPoisonedUnderAsan) {
    MonotonicArena arena(4096);
    auto* kept = static_cast<std::byte*>(arena.allocate(64, 64));
    const MonotonicArena::Marker marker = arena.marker();
    auto* freed = static_cast<std::byte*>(arena.allocate(64, 64));
    EXPECT_FALSE(__asan_address_is_poisoned(freed));
    arena.rewind(marker);
    EXPECT_TRUE(__asan_address_is_poisoned(freed));
    EXPECT_FALSE(__asan_address_is_poisoned(kept));
    EXPECT_TRUE(__asan_address_is_poisoned(kept + 64)); // never handed out
}

TEST(MonotonicArenaTest, CallerBufferIsUnpoisonedAfterDestruction) {
    alignas(16) std::byte storage[256];
    {
        MonotonicArena arena(storage, std::pmr::null_memory_resource());
        EXPECT_TRUE(__asan_address_is_poisoned(storage + 128));
    }
    EXPECT_FALSE(__asan_address_is_poisoned(storage + 128));
}
#endif

} // namespace
} // namespace degitx
