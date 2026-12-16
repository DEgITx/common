#include <degitx/core/assert.hpp>
#include <degitx/core/detail/immortal.hpp>
#include <degitx/metrics/registry.hpp>

#include <algorithm>
#include <concepts>
#include <ranges>
#include <utility>

namespace degitx::metrics {
namespace {

constexpr std::span<const std::string_view> kNoLabels;

} // namespace

std::string_view to_string(MetricType type) noexcept {
    switch (type) {
    case MetricType::counter:
        return "counter";
    case MetricType::gauge:
        return "gauge";
    case MetricType::histogram:
        return "histogram";
    }
    return "unknown";
}

namespace detail {

FamilyBase::FamilyBase(MetricType type, std::string_view name, std::string_view help,
                       std::span<const std::string_view> label_names,
                       std::span<const double> bounds)
    : type_(type),
      name_(name),
      help_(help),
      label_names_(label_names.begin(), label_names.end()),
      bounds_(bounds.begin(), bounds.end()) {}

FamilyBase::~FamilyBase() = default;

void FamilyBase::check_label_count(std::size_t count) const {
    DEGITX_CHECK_MSG(count == label_names_.size(), "metrics: '{}' takes {} label values, got {}",
                     name_, label_names_.size(), count);
}

bool FamilyBase::same_definition(MetricType type, std::string_view help,
                                 std::span<const std::string_view> label_names,
                                 std::span<const double> bounds) const noexcept {
    return type == type_ && help == help_ && std::ranges::equal(label_names, label_names_) &&
           std::ranges::equal(bounds, bounds_);
}

} // namespace detail

template <class Metric>
Family<Metric>::Family(MetricType type, std::string_view name, std::string_view help,
                       std::span<const std::string_view> label_names,
                       std::span<const double> bounds)
    : FamilyBase(type, name, help, label_names, bounds) {}

template <class Metric>
Metric& Family<Metric>::with(std::span<const std::string_view> label_values) {
    check_label_count(label_values.size());
    const std::lock_guard lock(mutex_);
    auto it = series_.find(label_values);
    if (it == series_.end()) {
        std::unique_ptr<Metric> metric;
        if constexpr (std::same_as<Metric, Histogram>) {
            metric = std::make_unique<Histogram>(bounds());
        } else {
            metric = std::make_unique<Metric>();
        }
        it = series_
                 .emplace(std::vector<std::string>(label_values.begin(), label_values.end()),
                          std::move(metric))
                 .first;
    }
    return *it->second;
}

template <class Metric>
Metric& Family<Metric>::with(std::initializer_list<std::string_view> label_values) {
    return with(std::span<const std::string_view>(label_values.begin(), label_values.size()));
}

template <class Metric>
void Family<Metric>::for_each(
    FunctionRef<void(std::span<const std::string> label_values, const Metric& metric)> visit)
    const {
    const std::lock_guard lock(mutex_);
    for (const auto& [label_values, metric] : series_) {
        visit(label_values, *metric);
    }
}

template <class Metric>
std::size_t Family<Metric>::size() const {
    const std::lock_guard lock(mutex_);
    return series_.size();
}

template class DEGITX_API_INSTANTIATION Family<Counter>;
template class DEGITX_API_INSTANTIATION Family<Gauge>;
template class DEGITX_API_INSTANTIATION Family<Histogram>;

Registry::Registry() = default;
Registry::~Registry() = default;

template <class Metric>
Family<Metric>& Registry::family(MetricType type, std::string_view name, std::string_view help,
                                 std::span<const std::string_view> label_names,
                                 std::span<const double> bounds) {
    DEGITX_CHECK_MSG(is_valid_metric_name(name), "metrics: invalid metric name '{}'", name);
    for (const std::string_view label : label_names) {
        DEGITX_CHECK_MSG(is_valid_label_name(label), "metrics: '{}' has an invalid label name '{}'",
                         name, label);
        DEGITX_CHECK_MSG(type != MetricType::histogram || label != "le",
                         "metrics: histogram '{}' cannot have the label 'le'", name);
        DEGITX_CHECK_MSG(std::ranges::count(label_names, label) == 1,
                         "metrics: '{}' repeats the label name '{}'", name, label);
    }
    DEGITX_CHECK_MSG(valid_buckets(bounds),
                     "metrics: histogram '{}' needs finite, strictly increasing bounds", name);

    const std::lock_guard lock(mutex_);
    auto it = families_.find(name);
    if (it == families_.end()) {
        it = families_
                 .emplace(std::string(name),
                          std::make_unique<Family<Metric>>(type, name, help, label_names, bounds))
                 .first;
    } else {
        DEGITX_CHECK_MSG(it->second->same_definition(type, help, label_names, bounds),
                         "metrics: '{}' is already registered with a different definition", name);
    }
    return static_cast<Family<Metric>&>(*it->second);
}

Counter& Registry::counter(std::string_view name, std::string_view help) {
    return counter_family(name, help, kNoLabels).with(kNoLabels);
}

Gauge& Registry::gauge(std::string_view name, std::string_view help) {
    return gauge_family(name, help, kNoLabels).with(kNoLabels);
}

Histogram& Registry::histogram(std::string_view name, std::string_view help,
                               std::span<const double> bounds) {
    return histogram_family(name, help, kNoLabels, bounds).with(kNoLabels);
}

Family<Counter>& Registry::counter_family(std::string_view name, std::string_view help,
                                          std::span<const std::string_view> label_names) {
    return family<Counter>(MetricType::counter, name, help, label_names, {});
}

Family<Gauge>& Registry::gauge_family(std::string_view name, std::string_view help,
                                      std::span<const std::string_view> label_names) {
    return family<Gauge>(MetricType::gauge, name, help, label_names, {});
}

Family<Histogram>& Registry::histogram_family(std::string_view name, std::string_view help,
                                              std::span<const std::string_view> label_names,
                                              std::span<const double> bounds) {
    return family<Histogram>(MetricType::histogram, name, help, label_names, bounds);
}

void Registry::for_each(FunctionRef<void(const detail::FamilyBase& family)> visit) const {
    const std::lock_guard lock(mutex_);
    for (const auto& [name, family] : families_) {
        visit(*family);
    }
}

std::size_t Registry::size() const {
    const std::lock_guard lock(mutex_);
    return families_.size();
}

// MSVC's std::map allocates when constructed; allocation failure terminates (ARCHITECTURE §6.3).
Registry& default_registry() noexcept { // NOLINT(bugprone-exception-escape)
    static degitx::detail::Immortal<Registry> registry;
    return *registry;
}

} // namespace degitx::metrics
