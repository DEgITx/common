#pragma once

// The timer queue of an event loop: an indexed 4-ary min-heap.
//
// Elements are identified by small dense ids (the loop's timer slots). The heap records where
// each id sits, so any element is removed or moved in O(log n): cancellation removes the entry
// at once instead of leaving a tombstone until its deadline. Ties on the deadline are broken by
// a sequence number, so timers with the same deadline fire in the order they were scheduled.
// A 4-ary heap is shallower than a binary one and keeps a node's children in one cache line.
//
// Not thread-safe; owned by one loop.

#include <degitx/async/clock.hpp>
#include <degitx/core/assert.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <utility>
#include <vector>

namespace degitx::async::detail {

class TimerHeap {
public:
    struct Entry {
        Clock::TimePoint deadline;
        std::uint64_t sequence = 0;
        std::uint32_t id = 0;
    };

    [[nodiscard]] bool empty() const noexcept { return heap_.empty(); }
    [[nodiscard]] std::size_t size() const noexcept { return heap_.size(); }

    [[nodiscard]] bool contains(std::uint32_t id) const noexcept {
        return id < positions_.size() && positions_[id] != kNotQueued;
    }

    // The earliest entry. The heap must not be empty.
    [[nodiscard]] const Entry& top() const noexcept {
        DEGITX_ASSERT(!heap_.empty());
        return heap_.front();
    }

    // Adds `id`, or moves it if it is queued already.
    void schedule(std::uint32_t id, Clock::TimePoint deadline, std::uint64_t sequence) {
        if (contains(id)) {
            const std::size_t index = positions_[id];
            heap_[index].deadline = deadline;
            heap_[index].sequence = sequence;
            restore(index);
            return;
        }
        if (id >= positions_.size()) {
            positions_.resize(std::size_t{id} + 1, kNotQueued);
        }
        heap_.push_back(Entry{.deadline = deadline, .sequence = sequence, .id = id});
        positions_[id] = static_cast<std::uint32_t>(heap_.size() - 1);
        sift_up(heap_.size() - 1);
    }

    // Removes `id` if it is queued; returns whether it was.
    bool erase(std::uint32_t id) noexcept {
        if (!contains(id)) {
            return false;
        }
        remove_at(positions_[id]);
        return true;
    }

    // Removes the earliest entry. The heap must not be empty.
    void pop() noexcept {
        DEGITX_ASSERT(!heap_.empty());
        remove_at(0);
    }

private:
    static constexpr std::uint32_t kNotQueued = (std::numeric_limits<std::uint32_t>::max)();
    static constexpr std::size_t kArity = 4;

    [[nodiscard]] static bool earlier(const Entry& a, const Entry& b) noexcept {
        return a.deadline < b.deadline || (a.deadline == b.deadline && a.sequence < b.sequence);
    }

    void place(std::size_t index, Entry entry) noexcept {
        positions_[entry.id] = static_cast<std::uint32_t>(index);
        heap_[index] = entry;
    }

    void remove_at(std::size_t index) noexcept {
        positions_[heap_[index].id] = kNotQueued;
        const Entry last = heap_.back();
        heap_.pop_back();
        if (index < heap_.size()) {
            place(index, last);
            restore(index);
        }
    }

    // Moves the entry at `index` up or down to where it belongs.
    void restore(std::size_t index) noexcept {
        if (index > 0 && earlier(heap_[index], heap_[(index - 1) / kArity])) {
            sift_up(index);
        } else {
            sift_down(index);
        }
    }

    void sift_up(std::size_t index) noexcept {
        const Entry entry = heap_[index];
        while (index > 0) {
            const std::size_t parent = (index - 1) / kArity;
            if (!earlier(entry, heap_[parent])) {
                break;
            }
            place(index, heap_[parent]);
            index = parent;
        }
        place(index, entry);
    }

    void sift_down(std::size_t index) noexcept {
        const Entry entry = heap_[index];
        for (;;) {
            const std::size_t first = (index * kArity) + 1;
            if (first >= heap_.size()) {
                break;
            }
            const std::size_t last = (std::min)(first + kArity, heap_.size());
            std::size_t best = first;
            for (std::size_t child = first + 1; child < last; ++child) {
                if (earlier(heap_[child], heap_[best])) {
                    best = child;
                }
            }
            if (!earlier(heap_[best], entry)) {
                break;
            }
            place(index, heap_[best]);
            index = best;
        }
        place(index, entry);
    }

    std::vector<Entry> heap_;
    std::vector<std::uint32_t> positions_; // by id: index in heap_, or kNotQueued
};

} // namespace degitx::async::detail
