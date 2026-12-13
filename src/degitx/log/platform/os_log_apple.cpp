#include <degitx/log/sinks.hpp>

#include <os/log.h>

#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace degitx::log {
namespace {

[[nodiscard]] os_log_type_t os_log_type(Level level) noexcept {
    switch (level) {
    case Level::trace:
    case Level::debug:
        return OS_LOG_TYPE_DEBUG;
    case Level::info:
        return OS_LOG_TYPE_INFO;
    case Level::warn:
        return OS_LOG_TYPE_DEFAULT;
    case Level::error:
    case Level::off:
        break;
    }
    return OS_LOG_TYPE_ERROR;
}

class OsLogSink final : public Sink {
public:
    explicit OsLogSink(std::string subsystem) : subsystem_(std::move(subsystem)) {}

    void write(const Record& record) noexcept override {
        text_.clear();
        append_escaped(text_, record.message);
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-vararg): os_log is a printf-style macro
        os_log_with_type(log_for(record.category), os_log_type(record.level), "%{public}s",
                         text_.c_str());
    }

private:
    // One os_log_t per category, created on first use and kept: the system caches them anyway.
    [[nodiscard]] os_log_t log_for(const Category* category) {
        for (const auto& [known, log] : logs_) {
            if (known == category) {
                return log;
            }
        }
        const std::string name(category != nullptr ? category->name() : "default");
        os_log_t log = os_log_create(subsystem_.c_str(), name.c_str());
        logs_.emplace_back(category, log);
        return log;
    }

    std::string subsystem_;
    std::string text_;
    std::vector<std::pair<const Category*, os_log_t>> logs_;
};

} // namespace

Result<std::shared_ptr<Sink>> os_log_sink(std::string_view subsystem) {
    if (subsystem.empty() || subsystem.find('\0') != std::string_view::npos) {
        return Error{Errc::invalid_argument,
                     "os_log subsystem must be non-empty without NUL bytes"};
    }
    return std::shared_ptr<Sink>(std::make_shared<OsLogSink>(std::string(subsystem)));
}

} // namespace degitx::log
