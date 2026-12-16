#pragma once

// Named metrics with labels: the Registry and its families.
//
//   metrics::Registry& registry = metrics::default_registry();
//   metrics::Counter& started = registry.counter("dx_jobs_started_total", "Jobs started.");
//
//   metrics::Family<metrics::Counter>& responses =
//       registry.counter_family("dx_http_responses_total", "HTTP responses.", {"method", "code"});
//   responses.with({"GET", "200"}).inc();
//
//   std::string page = metrics::write_prometheus(registry);   // exposition.hpp
//
// A family is one metric name with a fixed list of label names; each distinct list of label
// values is one series (a Counter, Gauge or Histogram), created on first use. Registering a name
// again with the same definition returns the existing family, so every module can declare what
// it uses. Names and label names are written in code, so a malformed name or a conflicting
// definition is a programming error (DEGITX_CHECK), not an Error. Label values can be anything,
// including untrusted text: exposition escapes them.
//
// Every distinct label value list creates a series that lives as long as the registry: keep
// label values to a small known set (methods, status codes, source kinds), never ids or URLs.
//
// Lifetime: families and series are never removed, so references to them stay valid while the
// registry lives; the default registry lives for the whole process. Look a series up once and
// keep the reference on hot paths: with() takes a lock and searches.
//
// Thread-safety: everything is thread-safe. Registration and with() take a mutex; metric
// updates are lock-free.

#include <degitx/core/export.hpp>
#include <degitx/core/function_ref.hpp>
#include <degitx/metrics/metric.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <initializer_list>
#include <map>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace degitx::metrics {

enum class MetricType : std::uint8_t {
    counter,
    gauge,
    histogram
};

// "counter", "gauge", "histogram": the Prometheus TYPE names.
[[nodiscard]] DEGITX_API std::string_view to_string(MetricType type) noexcept;

// Prometheus metric names: [a-zA-Z_:][a-zA-Z0-9_:]*.
[[nodiscard]] constexpr bool is_valid_metric_name(std::string_view name) noexcept {
    if (name.empty() || (name.front() >= '0' && name.front() <= '9')) {
        return false;
    }
    return std::ranges::all_of(name, [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
               c == '_' || c == ':';
    });
}

// Prometheus label names: [a-zA-Z_][a-zA-Z0-9_]*, except names starting with "__" (reserved).
[[nodiscard]] constexpr bool is_valid_label_name(std::string_view name) noexcept {
    if (name.empty() || (name.front() >= '0' && name.front() <= '9') || name.starts_with("__")) {
        return false;
    }
    return std::ranges::all_of(name, [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
               c == '_';
    });
}

class Registry;

namespace detail {

// Orders label value lists lexicographically, and compares stored lists with looked-up ones.
struct LabelValuesLess {
    using is_transparent = void;

    template <class A, class B>
    [[nodiscard]] bool operator()(const A& a, const B& b) const noexcept {
        return std::ranges::lexicographical_compare(a, b);
    }
};

// The definition shared by every family type.
class FamilyBase {
public:
    FamilyBase(const FamilyBase&) = delete;
    FamilyBase& operator=(const FamilyBase&) = delete;
    FamilyBase(FamilyBase&&) = delete;
    FamilyBase& operator=(FamilyBase&&) = delete;
    DEGITX_API virtual ~FamilyBase();

    [[nodiscard]] std::string_view name() const noexcept { return name_; }
    [[nodiscard]] std::string_view help() const noexcept { return help_; }
    [[nodiscard]] MetricType type() const noexcept { return type_; }
    [[nodiscard]] std::span<const std::string> label_names() const noexcept { return label_names_; }
    // Histogram bucket bounds; empty for other types.
    [[nodiscard]] std::span<const double> bounds() const noexcept { return bounds_; }

protected:
    DEGITX_API FamilyBase(MetricType type, std::string_view name, std::string_view help,
                          std::span<const std::string_view> label_names,
                          std::span<const double> bounds);

    DEGITX_API void check_label_count(std::size_t count) const;

    mutable std::mutex mutex_;

private:
    friend class metrics::Registry;

    [[nodiscard]] DEGITX_API bool same_definition(MetricType type, std::string_view help,
                                                  std::span<const std::string_view> label_names,
                                                  std::span<const double> bounds) const noexcept;

    MetricType type_;
    std::string name_;
    std::string help_;
    std::vector<std::string> label_names_;
    std::vector<double> bounds_;
};

} // namespace detail

// All series of one metric name. Metric is Counter, Gauge or Histogram.
template <class Metric>
class Family final : public detail::FamilyBase {
public:
    // The series with these label values, one per label name in order, created on first use.
    // A wrong number of values is DEGITX_CHECK. The reference stays valid as long as the
    // registry.
    [[nodiscard]] DEGITX_API Metric& with(std::span<const std::string_view> label_values);
    // Out of line, as every member of this explicitly instantiated template (see below).
    [[nodiscard]] DEGITX_API Metric& with(std::initializer_list<std::string_view> label_values);

    // Calls `visit` with the label values and the metric of every series, ordered by label
    // values. The family is locked meanwhile: `visit` must not call with() on it.
    DEGITX_API void for_each(
        FunctionRef<void(std::span<const std::string> label_values, const Metric& metric)> visit)
        const;

    // The number of series.
    [[nodiscard]] DEGITX_API std::size_t size() const;

    // Created by Registry; public for std::make_unique. Not copyable or movable (as the base).
    DEGITX_API Family(MetricType type, std::string_view name, std::string_view help,
                      std::span<const std::string_view> label_names,
                      std::span<const double> bounds);

private:
    std::map<std::vector<std::string>, std::unique_ptr<Metric>, detail::LabelValuesLess> series_;
};

// Instantiated in registry.cpp, whose member definitions are exported (the members are
// DEGITX_API above). No member may be defined inline in the class: GCC does not instantiate the
// inline members of an extern template without optimization and calls the library's copy, which
// a shared build hides (-fvisibility-inlines-hidden). DEGITX_API_EXTERN_TEMPLATE here and
// DEGITX_API_INSTANTIATION in registry.cpp: GCC and Clang take the members' visibility from the
// instantiation (<degitx/core/export.hpp>).
extern template class DEGITX_API_EXTERN_TEMPLATE Family<Counter>;
extern template class DEGITX_API_EXTERN_TEMPLATE Family<Gauge>;
extern template class DEGITX_API_EXTERN_TEMPLATE Family<Histogram>;

// A set of metric families, ordered by name.
class Registry {
public:
    DEGITX_API Registry();
    Registry(const Registry&) = delete;
    Registry& operator=(const Registry&) = delete;
    Registry(Registry&&) = delete;
    Registry& operator=(Registry&&) = delete;
    DEGITX_API ~Registry();

    // A metric without labels. `help` is one line of description; it may be empty.
    [[nodiscard]] DEGITX_API Counter& counter(std::string_view name, std::string_view help);
    [[nodiscard]] DEGITX_API Gauge& gauge(std::string_view name, std::string_view help);
    [[nodiscard]] DEGITX_API Histogram& histogram(std::string_view name, std::string_view help,
                                                  std::span<const double> bounds = kDefaultBuckets);

    // A family with labels. Label names must be valid, distinct, and not "le" for histograms.
    [[nodiscard]] DEGITX_API Family<Counter>&
    counter_family(std::string_view name, std::string_view help,
                   std::span<const std::string_view> label_names);
    [[nodiscard]] Family<Counter>&
    counter_family(std::string_view name, std::string_view help,
                   std::initializer_list<std::string_view> label_names) {
        return counter_family(name, help, as_span(label_names));
    }
    [[nodiscard]] DEGITX_API Family<Gauge>&
    gauge_family(std::string_view name, std::string_view help,
                 std::span<const std::string_view> label_names);
    [[nodiscard]] Family<Gauge>& gauge_family(std::string_view name, std::string_view help,
                                              std::initializer_list<std::string_view> label_names) {
        return gauge_family(name, help, as_span(label_names));
    }
    [[nodiscard]] DEGITX_API Family<Histogram>&
    histogram_family(std::string_view name, std::string_view help,
                     std::span<const std::string_view> label_names,
                     std::span<const double> bounds = kDefaultBuckets);
    [[nodiscard]] Family<Histogram>&
    histogram_family(std::string_view name, std::string_view help,
                     std::initializer_list<std::string_view> label_names,
                     std::span<const double> bounds = kDefaultBuckets) {
        return histogram_family(name, help, as_span(label_names), bounds);
    }

    // Calls `visit` for every family, ordered by name. The registry is locked meanwhile:
    // `visit` must not register families (it may lock the families themselves).
    DEGITX_API void for_each(FunctionRef<void(const detail::FamilyBase& family)> visit) const;

    // The number of families.
    [[nodiscard]] DEGITX_API std::size_t size() const;

private:
    template <class Metric>
    Family<Metric>& family(MetricType type, std::string_view name, std::string_view help,
                           std::span<const std::string_view> label_names,
                           std::span<const double> bounds);

    static std::span<const std::string_view>
    as_span(std::initializer_list<std::string_view> list) noexcept {
        return {list.begin(), list.size()};
    }

    mutable std::mutex mutex_;
    std::map<std::string, std::unique_ptr<detail::FamilyBase>, std::less<>> families_;
};

// The process-wide registry, for metrics that the library and the application share. It is
// never destroyed, so metrics can be updated from static destructors and exiting threads.
[[nodiscard]] DEGITX_API Registry& default_registry() noexcept;

} // namespace degitx::metrics
