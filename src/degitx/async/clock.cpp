#include <degitx/async/clock.hpp>
#include <degitx/core/detail/immortal.hpp>

namespace degitx::async {
namespace {

class SteadyClock final : public Clock {
public:
    [[nodiscard]] TimePoint now() const noexcept override {
        return std::chrono::steady_clock::now();
    }
};

} // namespace

Clock::~Clock() = default;

Clock& steady_clock() noexcept {
    // Never destroyed: loops may still run during static destruction.
    static degitx::detail::Immortal<SteadyClock> clock;
    return *clock;
}

} // namespace degitx::async
