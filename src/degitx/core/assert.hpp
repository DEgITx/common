#pragma once

// Assertions for broken invariants (programming errors). Recoverable failures are not
// assertions: they return degitx::Result (see result.hpp).
//
//   DEGITX_ASSERT(cond)                 debug builds only. In release builds the expression is
//   DEGITX_ASSERT_MSG(cond, fmt, ...)   still compiled (type-checked) but never evaluated.
//   DEGITX_CHECK(cond)                  always on: cheap checks that guard memory safety.
//   DEGITX_CHECK_MSG(cond, fmt, ...)
//   DEGITX_UNREACHABLE()                checked in debug builds; an optimizer hint in release.
//
// The _MSG variants take a std::format string; the message is formatted only on failure.
// Assertions work inside constexpr functions: a failing one during constant evaluation is a
// compile error.
//
// DEGITX_ASSERTS_ENABLED (0/1) defaults to 1 unless NDEBUG is defined. A consumer may define it
// project-wide; it must be the same in every translation unit.
//
// A failure calls the installed handler and then aborts the process. There is no "continue"
// mode: code after a failed check never runs. Tests verify failures with death tests.

#include <degitx/core/compiler.hpp>
#include <degitx/core/export.hpp>

#include <cstdint>
#include <format>
#include <source_location>
#include <string>
#include <string_view>
#include <utility>

#ifndef DEGITX_ASSERTS_ENABLED
#ifdef NDEBUG
#define DEGITX_ASSERTS_ENABLED 0
#else
#define DEGITX_ASSERTS_ENABLED 1
#endif
#endif

namespace degitx {

enum class AssertKind : std::uint8_t {
    assertion,   // DEGITX_ASSERT*
    check,       // DEGITX_CHECK*
    unreachable, // DEGITX_UNREACHABLE
};

[[nodiscard]] DEGITX_API std::string_view to_string(AssertKind kind) noexcept;

// What failed and where. The views are valid only during the handler call.
struct AssertFailure {
    AssertKind kind = AssertKind::check;
    std::string_view expression; // source text of the condition; empty for unreachable
    std::string_view message;    // formatted _MSG text; may be empty
    std::source_location location;
};

// Reports a failure, e.g. logs it and flushes logs. It must not return normally and must not
// throw; if it returns, the process is aborted anyway. It may be called concurrently from
// several threads. A failure inside the handler skips the handler and aborts directly.
using AssertHandler = void (*)(const AssertFailure& failure) noexcept;

// Installs `handler` process-wide and returns the previous one. nullptr restores the default
// handler, which writes the failure to stderr. Thread-safe.
DEGITX_API AssertHandler set_assert_handler(AssertHandler handler) noexcept;

// Writes the standard one-line report of `failure` to stderr and flushes it. Usable by custom
// handlers that only add behaviour.
DEGITX_API void write_assert_failure(const AssertFailure& failure) noexcept;

namespace detail {

[[noreturn]] DEGITX_API DEGITX_COLD DEGITX_NOINLINE void
assert_failed(AssertKind kind, std::string_view expression, std::string_view message,
              const std::source_location& location) noexcept;

// std::format may throw (bad_alloc); terminating from here is acceptable for a failure report.
// NOLINTBEGIN(bugprone-exception-escape)
template <class... Args>
[[noreturn]] DEGITX_COLD DEGITX_NOINLINE void
assert_failed_fmt(AssertKind kind, std::string_view expression,
                  const std::source_location& location, std::format_string<Args...> format,
                  Args&&... args) noexcept {
    const std::string message = std::format(format, std::forward<Args>(args)...);
    assert_failed(kind, expression, message, location);
}
// NOLINTEND(bugprone-exception-escape)

// The condition goes through a function so that constant conditions (sizeof checks, constexpr
// flags) do not trigger "conditional expression is constant" warnings. Not DEGITX_FORCEINLINE:
// MSVC cannot inline forced-inline functions into coroutines in some builds (C4714 with
// /fsanitize=address, an error under /WX), and a function this small is inlined anyway.
[[nodiscard]] constexpr bool is_false(bool condition) noexcept {
    return !condition;
}

} // namespace detail
} // namespace degitx

#define DEGITX_DETAIL_ASSERT(kind, cond)                                                           \
    do {                                                                                           \
        if (::degitx::detail::is_false(static_cast<bool>(cond))) [[unlikely]] {                    \
            ::degitx::detail::assert_failed(kind, #cond, {}, ::std::source_location::current());   \
        }                                                                                          \
    } while (false)

#define DEGITX_DETAIL_ASSERT_MSG(kind, cond, ...)                                                  \
    do {                                                                                           \
        if (::degitx::detail::is_false(static_cast<bool>(cond))) [[unlikely]] {                    \
            ::degitx::detail::assert_failed_fmt(kind, #cond, ::std::source_location::current(),    \
                                                __VA_ARGS__);                                      \
        }                                                                                          \
    } while (false)

#define DEGITX_CHECK(cond) DEGITX_DETAIL_ASSERT(::degitx::AssertKind::check, cond)
#define DEGITX_CHECK_MSG(cond, ...)                                                                \
    DEGITX_DETAIL_ASSERT_MSG(::degitx::AssertKind::check, cond, __VA_ARGS__)

#if DEGITX_ASSERTS_ENABLED

#define DEGITX_ASSERT(cond) DEGITX_DETAIL_ASSERT(::degitx::AssertKind::assertion, cond)
#define DEGITX_ASSERT_MSG(cond, ...)                                                               \
    DEGITX_DETAIL_ASSERT_MSG(::degitx::AssertKind::assertion, cond, __VA_ARGS__)
#define DEGITX_UNREACHABLE()                                                                       \
    ::degitx::detail::assert_failed(::degitx::AssertKind::unreachable, {}, {},                     \
                                    ::std::source_location::current())

#else

// The discarded branch keeps the expression compiled, so disabled assertions cannot rot and
// variables used only by assertions do not become "unused".
#define DEGITX_ASSERT(cond)                                                                        \
    do {                                                                                           \
        if constexpr (false) {                                                                     \
            static_cast<void>(cond);                                                               \
        }                                                                                          \
    } while (false)
#define DEGITX_ASSERT_MSG(cond, ...)                                                               \
    do {                                                                                           \
        if constexpr (false) {                                                                     \
            static_cast<void>(cond);                                                               \
            ::degitx::detail::assert_failed_fmt(::degitx::AssertKind::assertion, #cond,            \
                                                ::std::source_location::current(), __VA_ARGS__);   \
        }                                                                                          \
    } while (false)
#define DEGITX_UNREACHABLE() DEGITX_ASSUME_UNREACHABLE()

#endif
