// The platform sinks where their facility does not exist. The real ones are in platform/.

#include <degitx/core/platform.hpp>
#include <degitx/log/sinks.hpp>

namespace degitx::log {

#if !DEGITX_OS_ANDROID
Result<std::shared_ptr<Sink>> logcat_sink(std::string_view /*tag*/) {
    return Error{Errc::unsupported, "logcat exists only on Android"};
}
#endif

#if !DEGITX_OS_APPLE
Result<std::shared_ptr<Sink>> os_log_sink(std::string_view /*subsystem*/) {
    return Error{Errc::unsupported, "os_log exists only on Apple platforms"};
}
#endif

#if !DEGITX_OS_WINDOWS
Result<std::shared_ptr<Sink>> debug_output_sink() {
    return Error{Errc::unsupported, "OutputDebugString exists only on Windows"};
}
#endif

} // namespace degitx::log
