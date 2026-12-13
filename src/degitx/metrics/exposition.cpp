#include <degitx/core/assert.hpp>
#include <degitx/core/utf8.hpp>
#include <degitx/metrics/exposition.hpp>

#include <array>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <system_error>

namespace degitx::metrics {
namespace {

void append_uint(std::string& out, std::uint64_t value) {
    std::array<char, 24> digits{};
    const auto [end, error] = std::to_chars(digits.data(), digits.data() + digits.size(), value);
    DEGITX_ASSERT(error == std::errc{});
    out.append(digits.data(), end);
}

// Go's ParseFloat syntax, which Prometheus reads: shortest round-trip digits, NaN, +Inf, -Inf.
void append_double(std::string& out, double value) {
    if (std::isnan(value)) {
        out.append("NaN");
        return;
    }
    if (std::isinf(value)) {
        out.append(value > 0 ? "+Inf" : "-Inf");
        return;
    }
    std::array<char, 32> digits{};
    const auto [end, error] = std::to_chars(digits.data(), digits.data() + digits.size(), value);
    DEGITX_ASSERT(error == std::errc{});
    out.append(digits.data(), end);
}

// Help text escapes '\\' and newline; label values also '"'. Invalid UTF-8 becomes U+FFFD.
void append_escaped(std::string& out, std::string_view text, bool label_value) {
    std::string sanitized;
    if (!utf8_is_valid(text)) {
        utf8_append_sanitized(sanitized, text);
        text = sanitized;
    }
    for (const char c : text) {
        switch (c) {
        case '\\':
            out.append("\\\\");
            break;
        case '\n':
            out.append("\\n");
            break;
        case '"':
            if (label_value) {
                out.append("\\\"");
            } else {
                out.push_back(c);
            }
            break;
        default:
            out.push_back(c);
            break;
        }
    }
}

// The family as its concrete type, which type() names.
template <class Metric>
const Family<Metric>& as_family(const detail::FamilyBase& family) noexcept {
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-static-cast-downcast): type() is the dynamic type
    return static_cast<const Family<Metric>&>(family);
}

class PrometheusWriter {
public:
    explicit PrometheusWriter(std::string& out) noexcept : out_(&out) {}

    void family(const detail::FamilyBase& family) {
        family_ = &family;
        header_written_ = false;
        switch (family.type()) {
        case MetricType::counter:
            as_family<Counter>(family).for_each(
                [this](std::span<const std::string> labels, const Counter& counter) {
                    sample({}, labels);
                    append_uint(*out_, counter.value());
                    out_->push_back('\n');
                });
            break;
        case MetricType::gauge:
            as_family<Gauge>(family).for_each(
                [this](std::span<const std::string> labels, const Gauge& gauge) {
                    sample({}, labels);
                    append_double(*out_, gauge.value());
                    out_->push_back('\n');
                });
            break;
        case MetricType::histogram:
            as_family<Histogram>(family).for_each(
                [this](std::span<const std::string> labels, const Histogram& histogram) {
                    write_histogram(labels, histogram);
                });
            break;
        }
    }

private:
    void write_histogram(std::span<const std::string> labels, const Histogram& histogram) {
        const HistogramSnapshot snapshot = histogram.snapshot();
        const std::span<const double> bounds = histogram.bounds();
        std::string le;
        for (std::size_t i = 0; i <= bounds.size(); ++i) {
            le.clear();
            if (i < bounds.size()) {
                append_double(le, bounds[i]);
            } else {
                le = "+Inf";
            }
            sample("_bucket", labels, le);
            append_uint(*out_, snapshot.cumulative[i]);
            out_->push_back('\n');
        }
        sample("_sum", labels);
        append_double(*out_, snapshot.sum);
        out_->push_back('\n');
        sample("_count", labels);
        append_uint(*out_, snapshot.count);
        out_->push_back('\n');
    }

    // Writes the family header before its first sample, then "name_suffix{labels} ".
    void sample(std::string_view suffix, std::span<const std::string> labels,
                std::string_view le = {}) {
        std::string& out = *out_;
        if (!header_written_) {
            header_written_ = true;
            if (!family_->help().empty()) {
                out.append("# HELP ").append(family_->name()).push_back(' ');
                append_escaped(out, family_->help(), false);
                out.push_back('\n');
            }
            out.append("# TYPE ").append(family_->name()).push_back(' ');
            out.append(to_string(family_->type())).push_back('\n');
        }
        out.append(family_->name()).append(suffix);
        const std::span<const std::string> names = family_->label_names();
        if (!names.empty() || !le.empty()) {
            out.push_back('{');
            for (std::size_t i = 0; i < names.size(); ++i) {
                if (i > 0) {
                    out.push_back(',');
                }
                out.append(names[i]).append("=\"");
                append_escaped(out, labels[i], true);
                out.push_back('"');
            }
            if (!le.empty()) {
                out.append(names.empty() ? "le=\"" : ",le=\"").append(le).push_back('"');
            }
            out.push_back('}');
        }
        out.push_back(' ');
    }

    std::string* out_;
    const detail::FamilyBase* family_ = nullptr;
    bool header_written_ = false;
};

void write_json_labels(json::Writer& writer, const detail::FamilyBase& family,
                       std::span<const std::string> labels) {
    writer.key("labels");
    writer.begin_object();
    const std::span<const std::string> names = family.label_names();
    for (std::size_t i = 0; i < names.size(); ++i) {
        writer.key(names[i]);
        writer.value(labels[i]);
    }
    writer.end_object();
}

void write_json_family(json::Writer& writer, const detail::FamilyBase& family) {
    writer.key(family.name());
    writer.begin_object();
    writer.key("type");
    writer.value(to_string(family.type()));
    writer.key("help");
    writer.value(family.help());
    writer.key("series");
    writer.begin_array();
    switch (family.type()) {
    case MetricType::counter:
        as_family<Counter>(family).for_each(
            [&](std::span<const std::string> labels, const Counter& counter) {
                writer.begin_object();
                write_json_labels(writer, family, labels);
                writer.key("value");
                writer.value(counter.value());
                writer.end_object();
            });
        break;
    case MetricType::gauge:
        as_family<Gauge>(family).for_each(
            [&](std::span<const std::string> labels, const Gauge& gauge) {
                writer.begin_object();
                write_json_labels(writer, family, labels);
                writer.key("value");
                writer.value(gauge.value());
                writer.end_object();
            });
        break;
    case MetricType::histogram:
        as_family<Histogram>(family).for_each(
            [&](std::span<const std::string> labels, const Histogram& histogram) {
                const HistogramSnapshot snapshot = histogram.snapshot();
                const std::span<const double> bounds = histogram.bounds();
                writer.begin_object();
                write_json_labels(writer, family, labels);
                writer.key("count");
                writer.value(snapshot.count);
                writer.key("sum");
                writer.value(snapshot.sum);
                writer.key("buckets");
                writer.begin_array();
                for (std::size_t i = 0; i < bounds.size(); ++i) {
                    writer.begin_object();
                    writer.key("le");
                    writer.value(bounds[i]);
                    writer.key("count");
                    writer.value(snapshot.cumulative[i]);
                    writer.end_object();
                }
                writer.end_array();
                writer.end_object();
            });
        break;
    }
    writer.end_array();
    writer.end_object();
}

} // namespace

void write_prometheus(std::string& out, const Registry& registry) {
    PrometheusWriter writer(out);
    registry.for_each([&](const detail::FamilyBase& family) { writer.family(family); });
}

std::string write_prometheus(const Registry& registry) {
    std::string out;
    write_prometheus(out, registry);
    return out;
}

void write_json(std::string& out, const Registry& registry, const json::WriteOptions& options) {
    json::Writer writer(out, options);
    writer.begin_object();
    registry.for_each([&](const detail::FamilyBase& family) { write_json_family(writer, family); });
    writer.end_object();
}

std::string write_json(const Registry& registry, const json::WriteOptions& options) {
    std::string out;
    write_json(out, registry, options);
    return out;
}

} // namespace degitx::metrics
