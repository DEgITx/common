// MonotonicArena vs std::pmr::monotonic_buffer_resource vs the global heap, on the arena use
// case: build a short-lived structure of many small allocations, drop it, repeat.

#include <degitx/core/arena.hpp>

#include <benchmark/benchmark.h>

#include <memory_resource>
#include <string>
#include <vector>

namespace {

constexpr int kStrings = 64;

void build(std::pmr::memory_resource* resource) {
    std::pmr::vector<std::pmr::string> parts(resource);
    for (int i = 0; i < kStrings; ++i) {
        parts.emplace_back("a value long enough to need its own allocation"); // uses `resource`
    }
    benchmark::DoNotOptimize(parts.data());
}

void BM_Build_Heap(benchmark::State& state) {
    for (auto _ : state) {
        build(std::pmr::new_delete_resource());
    }
    state.SetItemsProcessed(state.iterations() * kStrings);
}
BENCHMARK(BM_Build_Heap);

void BM_Build_StdMonotonic(benchmark::State& state) {
    std::pmr::monotonic_buffer_resource resource(4096);
    for (auto _ : state) {
        build(&resource);
        resource.release(); // returns the blocks to the heap every time
    }
    state.SetItemsProcessed(state.iterations() * kStrings);
}
BENCHMARK(BM_Build_StdMonotonic);

void BM_Build_MonotonicArena(benchmark::State& state) {
    degitx::MonotonicArena arena(4096);
    for (auto _ : state) {
        const degitx::ArenaScope scope(arena); // keeps the blocks
        build(&arena);
    }
    state.SetItemsProcessed(state.iterations() * kStrings);
}
BENCHMARK(BM_Build_MonotonicArena);

void BM_Allocate_MonotonicArena(benchmark::State& state) {
    degitx::MonotonicArena arena(1 << 20);
    int count = 0;
    for (auto _ : state) {
        benchmark::DoNotOptimize(arena.allocate(32, 8));
        if (++count == 4096) {
            arena.reset();
            count = 0;
        }
    }
}
BENCHMARK(BM_Allocate_MonotonicArena);

} // namespace
