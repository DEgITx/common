#include <degitx/core/utf16.hpp>
#include <degitx/log/sinks.hpp>

#include <windows.h>

#include <memory>
#include <string>

namespace degitx::log {
namespace {

class DebugOutputSink final : public Sink {
public:
    void write(const Record& record) noexcept override {
        line_.clear();
        append_line(line_, record, LineFormat{.thread = true});
        // The line is valid UTF-8 (append_line escapes the message), so this cannot fail.
        const Result<std::u16string> wide = utf8_to_utf16(line_);
        if (wide) {
            OutputDebugStringW(reinterpret_cast<const wchar_t*>(wide->c_str()));
        }
    }

private:
    std::string line_;
};

} // namespace

Result<std::shared_ptr<Sink>> debug_output_sink() {
    return std::shared_ptr<Sink>(std::make_shared<DebugOutputSink>());
}

} // namespace degitx::log
