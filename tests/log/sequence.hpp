#pragma once

// Checks messages "<thread> <index>" logged by several threads: every thread's indexes must
// arrive in increasing order, each at most once (exactly once when `complete`).

#include <degitx/core/parse.hpp>
#include <degitx/core/strings.hpp>

#include <gtest/gtest.h>

#include <string>
#include <vector>

namespace degitx::test {

inline void expect_sequences(const std::vector<std::string>& messages, int threads, int records,
                             bool complete) {
    std::vector<int> next(static_cast<std::size_t>(threads), 0);
    for (const std::string& message : messages) {
        const auto parts = split_once(message, ' ');
        ASSERT_TRUE(parts) << message;
        const Result<int> thread = parse_int<int>(parts->first);
        const Result<int> index = parse_int<int>(parts->second);
        ASSERT_TRUE(thread && index) << message;
        ASSERT_GE(*thread, 0);
        ASSERT_LT(*thread, threads);
        int& expected = next[static_cast<std::size_t>(*thread)];
        if (complete) {
            ASSERT_EQ(*index, expected) << "thread " << *thread;
        } else {
            ASSERT_GE(*index, expected) << "thread " << *thread << " went back";
        }
        expected = *index + 1;
    }
    if (complete) {
        for (int t = 0; t < threads; ++t) {
            EXPECT_EQ(next[static_cast<std::size_t>(t)], records) << "thread " << t;
        }
    }
}

} // namespace degitx::test
