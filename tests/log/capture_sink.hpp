#pragma once

// A sink that keeps what it receives, for tests; and a fixture that installs one and restores
// the process-wide logger afterwards.

#include <degitx/log/category.hpp>
#include <degitx/log/logger.hpp>
#include <degitx/log/sink.hpp>

#include <gtest/gtest.h>

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace degitx::test {

struct CapturedRecord {
    log::Level level = log::Level::info;
    std::string category;
    std::string message;
    std::uint64_t thread_id = 0;
    std::string file;
    std::uint32_t line = 0;
    UtcTime time{};
};

class CaptureSink final : public log::Sink {
public:
    void write(const log::Record& record) noexcept override {
        std::unique_lock lock(mutex_);
        ++writing_;
        changed_.notify_all();
        changed_.wait(lock, [this] { return !blocked_; });
        --writing_;
        records_.push_back({
            .level = record.level,
            .category = std::string(record.category->name()),
            .message = std::string(record.message),
            .thread_id = record.thread_id,
            .file = std::string(record.file),
            .line = record.line,
            .time = record.time,
        });
        if (on_write_) {
            on_write_(record);
        }
    }

    void flush() noexcept override { flushes_.fetch_add(1, std::memory_order_relaxed); }

    [[nodiscard]] std::vector<CapturedRecord> records() const {
        const std::lock_guard lock(mutex_);
        return records_;
    }

    [[nodiscard]] std::vector<std::string> messages() const {
        const std::lock_guard lock(mutex_);
        std::vector<std::string> result;
        result.reserve(records_.size());
        for (const CapturedRecord& record : records_) {
            result.push_back(record.message);
        }
        return result;
    }

    [[nodiscard]] std::size_t size() const {
        const std::lock_guard lock(mutex_);
        return records_.size();
    }

    [[nodiscard]] int flushes() const { return flushes_.load(std::memory_order_relaxed); }

    // While blocked, write() waits: a stand-in for a stuck disk.
    void block() {
        const std::lock_guard lock(mutex_);
        blocked_ = true;
    }
    void release() {
        const std::lock_guard lock(mutex_);
        blocked_ = false;
        changed_.notify_all();
    }
    // Waits until a write() call is waiting in block().
    void wait_until_writing() {
        std::unique_lock lock(mutex_);
        changed_.wait(lock, [this] { return writing_ > 0; });
    }

    // Called inside write(), after the record is stored (single-threaded tests only).
    void on_write(std::function<void(const log::Record&)> callback) {
        on_write_ = std::move(callback);
    }

private:
    mutable std::mutex mutex_;
    std::condition_variable changed_;
    std::vector<CapturedRecord> records_;
    bool blocked_ = false;
    int writing_ = 0;
    std::atomic<int> flushes_{0};
    std::function<void(const log::Record&)> on_write_;
};

// Installs a CaptureSink as the only sink and resets the levels; restores both afterwards.
class LogTest : public ::testing::Test {
protected:
    void SetUp() override {
        log::clear_sinks();
        ASSERT_TRUE(log::set_levels("info"));
        sink_ = std::make_shared<CaptureSink>();
        log::add_sink(sink_);
    }

    void TearDown() override {
        log::clear_sinks();
        ASSERT_TRUE(log::set_levels("info"));
    }

    [[nodiscard]] CaptureSink& sink() { return *sink_; }

private:
    std::shared_ptr<CaptureSink> sink_;
};

} // namespace degitx::test
