#include <degitx/async/stop.hpp>
#include <degitx/core/assert.hpp>

namespace degitx::async::detail {

void StopRegistration::attach(StopToken token, Fn fn, void* context) noexcept {
    DEGITX_ASSERT_MSG(source_ == nullptr, "StopRegistration attached twice");
    StopSource* const source = token.source_;
    if (source == nullptr) {
        return;
    }
    if (source->requested_) {
        fn(context);
        return;
    }
    source_ = source;
    fn_ = fn;
    context_ = context;
    next_ = source->head_;
    if (next_ != nullptr) {
        next_->prev_ = this;
    }
    source->head_ = this;
}

void StopRegistration::detach() noexcept {
    if (source_ == nullptr) {
        return;
    }
    if (prev_ != nullptr) {
        prev_->next_ = next_;
    } else {
        source_->head_ = next_;
    }
    if (next_ != nullptr) {
        next_->prev_ = prev_;
    }
    source_ = nullptr;
    prev_ = nullptr;
    next_ = nullptr;
}

} // namespace degitx::async::detail

namespace degitx::async {

StopSource::~StopSource() {
    DEGITX_CHECK_MSG(head_ == nullptr, "StopSource destroyed while callbacks are registered");
}

bool StopSource::request_stop() noexcept {
    if (requested_) {
        return false;
    }
    requested_ = true;
    // Unlink each registration before calling it: the callback may destroy other registrations
    // (and its own), which then find themselves detached or unlink from a consistent list.
    while (head_ != nullptr) {
        detail::StopRegistration* const registration = head_;
        head_ = registration->next_;
        if (head_ != nullptr) {
            head_->prev_ = nullptr;
        }
        registration->source_ = nullptr;
        registration->next_ = nullptr;
        registration->fn_(registration->context_);
    }
    return true;
}

} // namespace degitx::async
