#pragma once

// Element types for container tests: count lifetime events and fail on demand.

#include <stdexcept>

namespace degitx::test {

struct TrackedCounters {
    int alive = 0;
    int constructed = 0;
    int copied = 0; // copy constructions and copy assignments
    int moved = 0;  // move constructions and move assignments
    int destroyed = 0;
    // Number of copies (and of moves, for a throwing-move type) that still succeed; the next
    // one throws std::runtime_error. Negative: never throw.
    int throw_after = -1;
};

// Holds an int; a moved-from object holds -1. Counters are per instantiation and not
// thread-safe: single-threaded tests only, reset() at the start of each test.
template <bool NothrowMove>
class BasicTracked {
public:
    static inline TrackedCounters counters;

    static void reset() { counters = {}; }

    BasicTracked() : BasicTracked(0) {}
    explicit BasicTracked(int value) : value_(value) { constructed(); }

    BasicTracked(const BasicTracked& other) : value_(other.value_) {
        maybe_throw();
        ++counters.copied;
        constructed();
    }

    BasicTracked(BasicTracked&& other) noexcept(NothrowMove) : value_(other.value_) {
        if constexpr (!NothrowMove) {
            maybe_throw();
        }
        other.value_ = -1;
        ++counters.moved;
        constructed();
    }

    BasicTracked& operator=(const BasicTracked& other) {
        maybe_throw();
        value_ = other.value_;
        ++counters.copied;
        return *this;
    }

    BasicTracked& operator=(BasicTracked&& other) noexcept(NothrowMove) {
        if constexpr (!NothrowMove) {
            maybe_throw();
        }
        value_ = other.value_;
        other.value_ = -1;
        ++counters.moved;
        return *this;
    }

    ~BasicTracked() {
        --counters.alive;
        ++counters.destroyed;
    }

    [[nodiscard]] int value() const { return value_; }

    friend bool operator==(const BasicTracked& a, const BasicTracked& b) {
        return a.value_ == b.value_;
    }

private:
    static void constructed() {
        ++counters.alive;
        ++counters.constructed;
    }

    static void maybe_throw() {
        if (counters.throw_after == 0) {
            throw std::runtime_error("tracked: armed failure");
        }
        if (counters.throw_after > 0) {
            --counters.throw_after;
        }
    }

    int value_;
};

using Tracked = BasicTracked<true>;
// Copyable, with a move constructor that is not noexcept: containers must copy it on growth.
using ThrowingMoveTracked = BasicTracked<false>;

} // namespace degitx::test
