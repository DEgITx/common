#include <degitx/core/bit_set.hpp>
#include <degitx/core/random.hpp>

#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>
#include <vector>

namespace degitx {
namespace {

std::vector<std::size_t> set_bits(const BitSet& bits) {
    std::vector<std::size_t> out;
    bits.for_each_set([&out](std::size_t i) { out.push_back(i); });
    return out;
}

std::vector<std::byte> bytes(std::initializer_list<int> values) {
    std::vector<std::byte> out;
    for (const int v : values) {
        out.push_back(static_cast<std::byte>(v));
    }
    return out;
}

TEST(BitSetTest, EmptySet) {
    const BitSet bits;
    EXPECT_TRUE(bits.empty());
    EXPECT_EQ(bits.size(), 0U);
    EXPECT_EQ(bits.count(), 0U);
    EXPECT_TRUE(bits.all());
    EXPECT_TRUE(bits.none());
    EXPECT_FALSE(bits.any());
    EXPECT_EQ(bits.find_first(), BitSet::npos);
    EXPECT_EQ(bits.find_first_unset(), BitSet::npos);
    EXPECT_EQ(bits.byte_size(), 0U);
    EXPECT_TRUE(bits.to_bytes(BitOrder::msb_first).empty());
}

TEST(BitSetTest, SetResetFlipAcrossWords) {
    BitSet bits(130);
    EXPECT_EQ(bits.size(), 130U);
    EXPECT_EQ(bits.words().size(), 3U);
    for (const std::size_t i : {0U, 63U, 64U, 127U, 129U}) {
        bits.set(i);
        EXPECT_TRUE(bits.test(i));
        EXPECT_TRUE(bits[i]);
    }
    EXPECT_EQ(bits.count(), 5U);
    EXPECT_EQ(set_bits(bits), (std::vector<std::size_t>{0, 63, 64, 127, 129}));
    bits.reset(63);
    bits.flip(64);
    bits.flip(1);
    bits.set(2, true);
    bits.set(0, false);
    EXPECT_EQ(set_bits(bits), (std::vector<std::size_t>{1, 2, 127, 129}));
}

TEST(BitSetTest, ConstructedSetAndUnusedBitsStayZero) {
    BitSet bits(70, true);
    EXPECT_EQ(bits.count(), 70U);
    EXPECT_TRUE(bits.all());
    EXPECT_EQ(bits.words()[1], (std::uint64_t{1} << 6) - 1); // bits past size() are zero
    bits.flip_all();
    EXPECT_TRUE(bits.none());
    EXPECT_EQ(bits.words()[1], 0U);
    bits.set_all();
    EXPECT_EQ(bits.count(), 70U);
    EXPECT_EQ(bits.words()[1], (std::uint64_t{1} << 6) - 1);
    bits.reset_all();
    EXPECT_TRUE(bits.none());
}

TEST(BitSetTest, ResizeKeepsBitsAndFillsNewOnes) {
    BitSet bits(3);
    bits.set(1);
    bits.resize(100, true); // the rest of the first word and the new word are set
    EXPECT_FALSE(bits.test(0));
    EXPECT_TRUE(bits.test(1));
    EXPECT_FALSE(bits.test(2));
    EXPECT_EQ(bits.count(), 98U);
    bits.resize(64);
    EXPECT_EQ(bits.count(), 62U);
    EXPECT_EQ(bits.words().size(), 1U);
    bits.resize(65); // the new bit is clear, no stale bit comes back
    EXPECT_FALSE(bits.test(64));
    bits.resize(2);
    EXPECT_EQ(bits.count(), 1U);
    bits.resize(64, false);
    EXPECT_EQ(bits.count(), 1U); // bits cut off by the shrink were cleared
    bits.clear();
    EXPECT_TRUE(bits.empty());
}

TEST(BitSetTest, FindNextAndUnset) {
    BitSet bits(200);
    EXPECT_EQ(bits.find_first(), BitSet::npos);
    EXPECT_EQ(bits.find_first_unset(), 0U);
    bits.set(5);
    bits.set(64);
    bits.set(199);
    EXPECT_EQ(bits.find_first(), 5U);
    EXPECT_EQ(bits.find_next(5), 5U);
    EXPECT_EQ(bits.find_next(6), 64U);
    EXPECT_EQ(bits.find_next(65), 199U);
    EXPECT_EQ(bits.find_next(200), BitSet::npos);
    EXPECT_EQ(bits.find_next(100000), BitSet::npos);

    bits.set_all();
    EXPECT_EQ(bits.find_first_unset(),
              BitSet::npos); // the unused bits of the last word do not count
    bits.reset(130);
    EXPECT_EQ(bits.find_first_unset(), 130U);
    EXPECT_EQ(bits.find_next_unset(131), BitSet::npos);
    EXPECT_FALSE(bits.all());
}

TEST(BitSetTest, SetOperations) {
    BitSet a(70);
    BitSet b(70);
    a.set(1);
    a.set(65);
    b.set(65);
    b.set(69);
    EXPECT_EQ(set_bits(a & b), (std::vector<std::size_t>{65}));
    EXPECT_EQ(set_bits(a | b), (std::vector<std::size_t>{1, 65, 69}));
    EXPECT_EQ(set_bits(a ^ b), (std::vector<std::size_t>{1, 69}));
    BitSet c = a;
    c.subtract(b);
    EXPECT_EQ(set_bits(c), (std::vector<std::size_t>{1}));
    EXPECT_TRUE(a.intersects(b));
    EXPECT_FALSE(c.intersects(b));
    EXPECT_TRUE(c.is_subset_of(a));
    EXPECT_FALSE(a.is_subset_of(c));
    EXPECT_NE(a, b);
    EXPECT_EQ(a, BitSet(a));
    EXPECT_NE(BitSet(3), BitSet(4)); // same bits, different sizes
}

// The result of a binary operator takes over the left operand's words: no second allocation.
TEST(BitSetTest, BinaryOperatorsDoNotCopyTheLeftOperand) {
    const BitSet mask(130, true);
    const auto keeps_memory = [&mask](auto operation) {
        BitSet bits(130, true);
        const BitSet::Word* const words = bits.words().data();
        const BitSet result = operation(std::move(bits), mask);
        return result.words().data() == words;
    };
    EXPECT_TRUE(keeps_memory([](BitSet a, const BitSet& b) { return std::move(a) & b; }));
    EXPECT_TRUE(keeps_memory([](BitSet a, const BitSet& b) { return std::move(a) | b; }));
    EXPECT_TRUE(keeps_memory([](BitSet a, const BitSet& b) { return std::move(a) ^ b; }));
}

TEST(BitSetTest, WireFormMsbFirstIsTheBitTorrentBitfield) {
    BitSet bits(10);
    bits.set(0); // high bit of byte 0
    bits.set(7); // low bit of byte 0
    bits.set(8); // high bit of byte 1
    EXPECT_EQ(bits.to_bytes(BitOrder::msb_first), bytes({0x81, 0x80}));
    EXPECT_EQ(bits.to_bytes(BitOrder::lsb_first), bytes({0x81, 0x01}));

    const auto parsed = BitSet::from_bytes(bytes({0x81, 0x80}), 10, BitOrder::msb_first);
    ASSERT_TRUE(parsed.has_value());
    EXPECT_EQ(*parsed, bits);
    const auto lsb = BitSet::from_bytes(bytes({0x81, 0x01}), 10, BitOrder::lsb_first);
    ASSERT_TRUE(lsb.has_value());
    EXPECT_EQ(*lsb, bits);
}

TEST(BitSetTest, WireFormRoundTripsAtEverySize) {
    Xoshiro256PlusPlus rng(42);
    for (std::size_t size = 0; size < 300; ++size) {
        BitSet bits(size);
        for (std::size_t i = 0; i < size; ++i) {
            bits.set(i, (rng() & 1U) != 0);
        }
        for (const BitOrder order : {BitOrder::lsb_first, BitOrder::msb_first}) {
            const std::vector<std::byte> wire = bits.to_bytes(order);
            ASSERT_EQ(wire.size(), (size + 7) / 8);
            const auto back = BitSet::from_bytes(wire, size, order);
            ASSERT_TRUE(back.has_value()) << size;
            EXPECT_EQ(*back, bits) << size;
        }
    }
}

TEST(BitSetTest, FromBytesRejectsWrongLengthAndSpareBits) {
    EXPECT_EQ(BitSet::from_bytes(bytes({0x00}), 9, BitOrder::msb_first).error(), Errc::parse_error);
    EXPECT_EQ(BitSet::from_bytes(bytes({0x00, 0x00, 0x00}), 9, BitOrder::msb_first).error(),
              Errc::parse_error);
    // 9 bits: byte 1 holds one bit, so its 7 low bits (msb_first) are spare.
    EXPECT_EQ(BitSet::from_bytes(bytes({0x00, 0x40}), 9, BitOrder::msb_first).error(),
              Errc::parse_error);
    EXPECT_TRUE(BitSet::from_bytes(bytes({0x00, 0x80}), 9, BitOrder::msb_first).has_value());
    EXPECT_EQ(BitSet::from_bytes(bytes({0x00, 0x02}), 9, BitOrder::lsb_first).error(),
              Errc::parse_error);
    EXPECT_TRUE(BitSet::from_bytes(bytes({0x00, 0x01}), 9, BitOrder::lsb_first).has_value());
    // A spare bit in the high bytes of a partial last word.
    EXPECT_EQ(
        BitSet::from_bytes(bytes({0, 0, 0, 0, 0, 0, 0, 0, 0x01, 0x10}), 76, BitOrder::lsb_first)
            .error(),
        Errc::parse_error);
    EXPECT_TRUE(BitSet::from_bytes({}, 0, BitOrder::msb_first).has_value());
}

TEST(BitSetTest, FromBytesRejectsSizesBeyondTheTarget) {
    const auto huge = BitSet::from_bytes({}, ~std::uint64_t{0}, BitOrder::msb_first);
    ASSERT_FALSE(huge.has_value());
    EXPECT_EQ(huge.error(), Errc::limit_exceeded);
    if constexpr (sizeof(std::size_t) < sizeof(std::uint64_t)) {
        EXPECT_EQ(BitSet::from_bytes({}, std::uint64_t{1} << 40, BitOrder::msb_first).error(),
                  Errc::limit_exceeded);
    }
}

TEST(BitSetDeathTest, SizeMismatchIsChecked) {
    BitSet a(10);
    const BitSet b(11);
    EXPECT_DEATH_IF_SUPPORTED(a &= b, "sizes differ");
    EXPECT_DEATH_IF_SUPPORTED(static_cast<void>(a.intersects(b)), "sizes differ");
    std::array<std::byte, 1> small{};
    EXPECT_DEATH_IF_SUPPORTED(a.write_bytes(small, BitOrder::msb_first), "bytes for");
}

#if DEGITX_ASSERTS_ENABLED
TEST(BitSetDeathTest, IndexOutOfRangeIsAsserted) {
    BitSet bits(10);
    EXPECT_DEATH_IF_SUPPORTED(static_cast<void>(bits.test(10)), "index < size_");
    EXPECT_DEATH_IF_SUPPORTED(bits.set(10), "index < size_");
}
#endif

} // namespace
} // namespace degitx
