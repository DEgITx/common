#include <degitx/core/assert.hpp>

#include <atomic>
#include <cstdio>
#include <cstdlib>

namespace degitx {
namespace {

// Process-wide by nature (ARCHITECTURE §2.6): the failure handler of the whole program.
// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables)
std::atomic<AssertHandler> g_handler{nullptr};

// Set while this thread runs a handler: a failure inside it must not recurse into the handler.
// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables)
thread_local bool t_in_handler = false;

} // namespace

std::string_view to_string(AssertKind kind) noexcept {
    switch (kind) {
    case AssertKind::assertion:
        return "assertion failed";
    case AssertKind::check:
        return "check failed";
    case AssertKind::unreachable:
        return "unreachable code reached";
    }
    return "assertion failed";
}

AssertHandler set_assert_handler(AssertHandler handler) noexcept {
    return g_handler.exchange(handler, std::memory_order_acq_rel);
}

void write_assert_failure(const AssertFailure& failure) noexcept {
    // stdio rather than iostreams or the log component: this must work before anything else is
    // initialized and after everything else is broken. One fprintf keeps the line together.
    const std::string_view kind = to_string(failure.kind);
    const std::string_view file = failure.location.file_name();
    const std::string_view function = failure.location.function_name();
    const char* const expression_sep = failure.expression.empty() ? "" : ": ";
    const char* const message_sep = failure.message.empty() ? "" : " - ";
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-vararg): one call keeps the report on one line
    std::fprintf(stderr, "degitx: %.*s%s%.*s%s%.*s\n    at %.*s:%u in %.*s\n",
                 static_cast<int>(kind.size()), kind.data(), expression_sep,
                 static_cast<int>(failure.expression.size()), failure.expression.data(),
                 message_sep, static_cast<int>(failure.message.size()), failure.message.data(),
                 static_cast<int>(file.size()), file.data(),
                 static_cast<unsigned>(failure.location.line()), static_cast<int>(function.size()),
                 function.data());
    std::fflush(stderr);
}

namespace detail {

void assert_failed(AssertKind kind, std::string_view expression, std::string_view message,
                   const std::source_location& location) noexcept {
    const AssertFailure failure{
        .kind = kind,
        .expression = expression,
        .message = message,
        .location = location,
    };
    AssertHandler handler = g_handler.load(std::memory_order_acquire);
    if (handler != nullptr && !t_in_handler) {
        t_in_handler = true;
        handler(failure);
    } else {
        write_assert_failure(failure);
    }
    std::abort();
}

} // namespace detail
} // namespace degitx
