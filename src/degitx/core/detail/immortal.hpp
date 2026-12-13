#pragma once

#include <utility>

namespace degitx::detail {

// Holds a T that is constructed in place and never destroyed: process-wide state (log sinks,
// the default metrics registry) must stay usable from static destructors and from threads still
// running at exit.
template <class T>
class Immortal {
public:
    template <class... Args>
    explicit Immortal(Args&&... args) : value(std::forward<Args>(args)...) {}

    Immortal(const Immortal&) = delete;
    Immortal& operator=(const Immortal&) = delete;
    Immortal(Immortal&&) = delete;
    Immortal& operator=(Immortal&&) = delete;
    ~Immortal() {} // NOLINT(modernize-use-equals-default): must not destroy value

    [[nodiscard]] T& operator*() noexcept { return value; }
    [[nodiscard]] T* operator->() noexcept { return &value; }

private:
    union {
        T value;
    };
};

} // namespace degitx::detail
