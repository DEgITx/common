#pragma once

// Cancellation of the tasks on one event loop: StopSource, StopToken, StopCallback.
//
//   async::StopSource source;
//   async::StopCallback on_stop(source.token(), [&] { abandon(); });
//   source.request_stop();                       // calls abandon() now, on this thread
//
// The shape of std::stop_source / std::stop_token / std::stop_callback, with one difference:
// a source belongs to the event loop thread of the tasks it cancels, and is not thread-safe
// (ADR 0007). Everything that reacts to a stop request (sleeps, waits, channel operations,
// child tasks) runs on that thread, so the request, the callbacks and the operations they
// cancel are ordered without atomics or locks, and an operation that completes in the same
// iteration as its cancellation sees one outcome, never both. To cancel from another thread,
// post the request to the loop: loop.post([&] { scope.request_stop(); }), with the source kept
// alive until the posted task has run.
//
// Lifetimes: a token is a reference to its source and is valid while the source lives (tasks
// cannot outlive the scope or the operation whose source they use). Every callback must be
// destroyed before its source (DEGITX_CHECK).

#include <degitx/core/export.hpp>

#include <concepts>
#include <type_traits>
#include <utility>

namespace degitx::async {

class StopSource;
class StopToken;

namespace detail {

// A registration with a source, made by the operations that can be cancelled: request_stop()
// calls fn(context) once. Not copyable or movable (the source links to it).
class StopRegistration {
public:
    using Fn = void (*)(void* context) noexcept;

    StopRegistration() noexcept = default;
    StopRegistration(const StopRegistration&) = delete;
    StopRegistration& operator=(const StopRegistration&) = delete;
    StopRegistration(StopRegistration&&) = delete;
    StopRegistration& operator=(StopRegistration&&) = delete;
    ~StopRegistration() { detach(); }

    // Registers with the token's source. If stop was already requested, calls fn(context) now
    // and stays detached. A token without a source never calls it.
    DEGITX_API void attach(StopToken token, Fn fn, void* context) noexcept;

    // Unregisters; does nothing if not attached (or already called).
    DEGITX_API void detach() noexcept;

    [[nodiscard]] bool attached() const noexcept { return source_ != nullptr; }

private:
    friend class async::StopSource;

    StopSource* source_ = nullptr;
    StopRegistration* prev_ = nullptr;
    StopRegistration* next_ = nullptr;
    Fn fn_ = nullptr;
    void* context_ = nullptr;
};

} // namespace detail

// Where a source's stop request can be observed. Cheap to copy (one pointer). A default token
// has no source: it never reports a request.
class StopToken {
public:
    StopToken() noexcept = default;

    [[nodiscard]] bool stop_requested() const noexcept;
    // Whether a stop can ever be requested (the token has a source).
    [[nodiscard]] bool stop_possible() const noexcept { return source_ != nullptr; }

    friend bool operator==(StopToken a, StopToken b) noexcept = default;

private:
    friend class StopSource;
    friend class detail::StopRegistration;

    explicit StopToken(StopSource* source) noexcept : source_(source) {}

    StopSource* source_ = nullptr;
};

// Requests cancellation once; loop-thread only (see the file comment). Not copyable or movable:
// tokens and callbacks refer to it.
class StopSource {
public:
    StopSource() noexcept = default;
    StopSource(const StopSource&) = delete;
    StopSource& operator=(const StopSource&) = delete;
    StopSource(StopSource&&) = delete;
    StopSource& operator=(StopSource&&) = delete;
    // Every callback registered with it must be gone (DEGITX_CHECK).
    DEGITX_API ~StopSource();

    // Requests stop and calls the registered callbacks, in no particular order, before
    // returning. True if this call made the request, false if it had been made before. The
    // source must outlive the call (callbacks must not destroy it).
    DEGITX_API bool request_stop() noexcept;

    [[nodiscard]] bool stop_requested() const noexcept { return requested_; }
    [[nodiscard]] StopToken token() noexcept { return StopToken(this); }

private:
    friend class detail::StopRegistration;

    detail::StopRegistration* head_ = nullptr;
    bool requested_ = false;
};

inline bool StopToken::stop_requested() const noexcept {
    return source_ != nullptr && source_->stop_requested();
}

// Calls `callback` when stop is requested through `token` (at once if it already was), unless
// destroyed first. The callback runs inside request_stop(), so it should only record the request
// or schedule work: it must not destroy the source. Not copyable or movable.
template <class Callback>
    requires std::invocable<Callback&> && std::is_nothrow_move_constructible_v<Callback>
class StopCallback {
public:
    StopCallback(StopToken token, Callback callback) noexcept : callback_(std::move(callback)) {
        registration_.attach(token, &invoke, this);
    }

    StopCallback(const StopCallback&) = delete;
    StopCallback& operator=(const StopCallback&) = delete;
    StopCallback(StopCallback&&) = delete;
    StopCallback& operator=(StopCallback&&) = delete;
    ~StopCallback() = default;

private:
    static void invoke(void* self) noexcept { static_cast<StopCallback*>(self)->callback_(); }

    Callback callback_;
    // Declared last: unregistered before the callback is destroyed.
    detail::StopRegistration registration_;
};

template <class Callback>
StopCallback(StopToken, Callback) -> StopCallback<Callback>;

} // namespace degitx::async
