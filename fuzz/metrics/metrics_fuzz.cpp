// Exposition of untrusted label values and help text: the Prometheus page stays valid UTF-8 with
// exactly the expected lines, each label value reads back (unescaped) as the sanitized input, and
// the JSON snapshot parses and returns the sanitized input.

#include <degitx/core/assert.hpp>
#include <degitx/core/utf8.hpp>
#include <degitx/json/parse.hpp>
#include <degitx/json/value.hpp>
#include <degitx/metrics/metrics.hpp>

#include <fuzz_target.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace {

// The value of the first `label="..."` in `line`, unescaped as Prometheus does.
std::string read_label_value(std::string_view line) {
    const std::size_t start = line.find("=\"");
    DEGITX_CHECK(start != std::string_view::npos);
    std::string value;
    for (std::size_t i = start + 2; i < line.size(); ++i) {
        const char c = line[i];
        if (c == '"') {
            return value;
        }
        if (c == '\\') {
            DEGITX_CHECK(i + 1 < line.size());
            const char escaped = line[++i];
            DEGITX_CHECK(escaped == '\\' || escaped == '"' || escaped == 'n');
            value.push_back(escaped == 'n' ? '\n' : escaped);
        } else {
            value.push_back(c);
        }
    }
    DEGITX_CHECK_MSG(false, "unterminated label value");
    return value;
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    using namespace degitx;
    using namespace degitx::metrics;
    const std::string_view input(reinterpret_cast<const char*>(data), size);
    // The first line is the help text, the rest one label value.
    const std::size_t split = std::min(input.find('\n'), input.size());
    const std::string_view help = input.substr(0, split);
    const std::string_view value = input.substr(std::min(split + 1, input.size()));

    Registry registry;
    registry.counter_family("fuzz_total", help, {"value"}).with({value}).inc();

    const std::string page = write_prometheus(registry);
    DEGITX_CHECK(utf8_is_valid(page));
    // # HELP (only if not empty), # TYPE, one sample: no input byte can add a line.
    const auto lines = static_cast<std::size_t>(std::ranges::count(page, '\n'));
    DEGITX_CHECK(lines == (help.empty() ? 2U : 3U));
    DEGITX_CHECK(page.ends_with(" 1\n"));
    const std::string_view sample =
        std::string_view(page).substr(page.rfind('\n', page.size() - 2) + 1);
    DEGITX_CHECK(sample.starts_with("fuzz_total{value=\""));
    DEGITX_CHECK(read_label_value(sample) == utf8_sanitize(value));

    const std::string text = write_json(registry);
    Result<json::Value> parsed = json::parse(text);
    DEGITX_CHECK(parsed.has_value());
    const json::Value& family = (*parsed)["fuzz_total"];
    DEGITX_CHECK(family["help"].get<std::string_view>() == utf8_sanitize(help));
    DEGITX_CHECK(family["series"][0]["labels"]["value"].get<std::string_view>() ==
                 utf8_sanitize(value));
    return 0;
}
