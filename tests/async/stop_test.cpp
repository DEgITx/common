#include <degitx/async/stop.hpp>

#include <gtest/gtest.h>

#include <memory>
#include <optional>

namespace degitx::async::test {
namespace {

TEST(StopTest, DefaultTokenNeverStops) {
    const StopToken token;
    EXPECT_FALSE(token.stop_possible());
    EXPECT_FALSE(token.stop_requested());
    int calls = 0;
    {
        const StopCallback callback(token, [&] { ++calls; });
    }
    EXPECT_EQ(calls, 0);
}

TEST(StopTest, RequestCallsCallbacksOnce) {
    StopSource source;
    const StopToken token = source.token();
    EXPECT_TRUE(token.stop_possible());
    EXPECT_FALSE(token.stop_requested());
    int first = 0;
    int second = 0;
    const StopCallback a(token, [&] { ++first; });
    const StopCallback b(token, [&] { ++second; });
    EXPECT_TRUE(source.request_stop());
    EXPECT_TRUE(token.stop_requested());
    EXPECT_EQ(first, 1);
    EXPECT_EQ(second, 1);
    EXPECT_FALSE(source.request_stop());
    EXPECT_EQ(first, 1);
    EXPECT_EQ(second, 1);
}

TEST(StopTest, CallbackAfterRequestRunsAtOnce) {
    StopSource source;
    source.request_stop();
    int calls = 0;
    const StopCallback callback(source.token(), [&] { ++calls; });
    EXPECT_EQ(calls, 1);
}

TEST(StopTest, DestroyedCallbackIsNotCalled) {
    StopSource source;
    int calls = 0;
    {
        const StopCallback callback(source.token(), [&] { ++calls; });
    }
    source.request_stop();
    EXPECT_EQ(calls, 0);
}

// Counts its call and destroys another callback (an std::optional<StopCallback<ResetOther>>).
struct ResetOther {
    int* calls;
    void* other;
    void operator()() const noexcept;
};
using ResetSlot = std::optional<StopCallback<ResetOther>>;
void ResetOther::operator()() const noexcept {
    ++*calls;
    static_cast<ResetSlot*>(other)->reset();
}

TEST(StopTest, CallbackMayDestroyOtherCallbacks) {
    StopSource source;
    int calls = 0;
    ResetSlot a;
    ResetSlot b;
    // Whichever runs first destroys the other, which must then not run.
    a.emplace(source.token(), ResetOther{&calls, &b});
    b.emplace(source.token(), ResetOther{&calls, &a});
    source.request_stop();
    EXPECT_EQ(calls, 1);
}

TEST(StopTest, LinkedSourcesPropagate) {
    StopSource parent;
    StopSource child;
    const StopCallback link(parent.token(), [&] { child.request_stop(); });
    int calls = 0;
    const StopCallback on_child(child.token(), [&] { ++calls; });
    parent.request_stop();
    EXPECT_TRUE(child.stop_requested());
    EXPECT_EQ(calls, 1);
}

TEST(StopTest, TokensCompareBySource) {
    StopSource a;
    StopSource b;
    EXPECT_EQ(a.token(), a.token());
    EXPECT_NE(a.token(), b.token());
    EXPECT_EQ(StopToken{}, StopToken{});
}

TEST(StopDeathTest, SourceOutlivesCallbacks) {
    EXPECT_DEATH_IF_SUPPORTED(
        {
            auto source = std::make_unique<StopSource>();
            const StopCallback callback(source->token(), [] {});
            source.reset();
        },
        "callbacks are registered");
}

} // namespace
} // namespace degitx::async::test
