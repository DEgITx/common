#include <degitx/core/scope_exit.hpp>

#include <gtest/gtest.h>

#include <string>

namespace {

int g_calls = 0;

void count_call() noexcept {
    ++g_calls;
}

TEST(ScopeExit, RunsOnScopeExit) {
    int calls = 0;
    {
        auto guard = degitx::ScopeExit{[&] { ++calls; }};
        EXPECT_EQ(calls, 0);
    }
    EXPECT_EQ(calls, 1);
}

TEST(ScopeExit, ReleaseDisarms) {
    int calls = 0;
    {
        auto guard = degitx::ScopeExit{[&] { ++calls; }};
        guard.release();
    }
    EXPECT_EQ(calls, 0);
}

TEST(ScopeExit, RunsInReverseOrderOfDeclaration) {
    std::string order;
    {
        auto first = degitx::ScopeExit{[&] { order += '1'; }};
        auto second = degitx::ScopeExit{[&] { order += '2'; }};
    }
    EXPECT_EQ(order, "21");
}

TEST(ScopeExit, AcceptsFunctionPointers) {
    g_calls = 0;
    {
        const degitx::ScopeExit guard{&count_call};
    }
    EXPECT_EQ(g_calls, 1);
}

} // namespace
