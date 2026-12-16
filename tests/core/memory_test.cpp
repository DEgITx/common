#include <degitx/core/memory.hpp>

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <utility>

namespace degitx {
namespace {

static_assert(align_up(0, 8) == 0);
static_assert(align_up(1, 8) == 8);
static_assert(align_up(8, 8) == 8);
static_assert(align_up(9, 4096) == 4096);
static_assert(align_up(SIZE_MAX - 7, 8) == SIZE_MAX - 7);

TEST(MemoryTest, IsAligned) {
    alignas(64) std::byte storage[128]{};
    EXPECT_TRUE(is_aligned(storage, 64));
    EXPECT_TRUE(is_aligned(storage + 32, 32));
    EXPECT_FALSE(is_aligned(storage + 32, 64));
    EXPECT_TRUE(is_aligned(storage + 1, 1));
}

TEST(AlignedBufferTest, AllocatesWithTheRequestedAlignment) {
    for (const std::size_t alignment : {1U, 16U, 64U, 4096U}) {
        AlignedBuffer buffer(100, alignment);
        ASSERT_NE(buffer.data(), nullptr);
        EXPECT_TRUE(is_aligned(buffer.data(), alignment));
        EXPECT_EQ(buffer.size(), 100U);
        EXPECT_EQ(buffer.alignment(), alignment);
        buffer.data()[99] = std::byte{1}; // the whole range is writable
    }
}

TEST(AlignedBufferTest, EmptyAllocatesNothing) {
    const AlignedBuffer none;
    EXPECT_TRUE(none.empty());
    EXPECT_EQ(none.data(), nullptr);
    const AlignedBuffer zero(0, 64);
    EXPECT_TRUE(zero.empty());
    EXPECT_EQ(zero.data(), nullptr);
}

TEST(AlignedBufferTest, MoveTransfersOwnership) {
    AlignedBuffer a(64, 64);
    std::byte* const block = a.data();
    AlignedBuffer b(std::move(a));
    EXPECT_EQ(b.data(), block);
    EXPECT_TRUE(a.empty()); // NOLINT(bugprone-use-after-move): moved-from is specified empty

    AlignedBuffer c(32);
    c = std::move(b);
    EXPECT_EQ(c.data(), block);
    EXPECT_EQ(c.alignment(), 64U);

    AlignedBuffer d;
    swap(c, d);
    EXPECT_EQ(d.data(), block);
    EXPECT_TRUE(c.empty());
}

TEST(AlignedBufferTest, ViewsAsTypedSpan) {
    AlignedBuffer buffer(10 * sizeof(float), 32);
    const auto floats = buffer.as_span<float>();
    EXPECT_EQ(floats.size(), 10U);
    floats[9] = 1.5F;
    EXPECT_EQ(buffer.as_span<float>()[9], 1.5F);
    EXPECT_EQ(buffer.bytes().size(), 40U);
}

TEST(AlignedBufferDeathTest, AlignmentMustBeAPowerOfTwo) {
    EXPECT_DEATH_IF_SUPPORTED(AlignedBuffer(16, 24), "not a power of two");
}

} // namespace
} // namespace degitx
