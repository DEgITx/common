#include <degitx/metrics/registry.hpp>

#include <gtest/gtest.h>
#include <support/joining_thread.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace degitx::metrics {
namespace {

TEST(MetricNamesTest, MetricNames) {
    static_assert(is_valid_metric_name("dx_http_requests_total"));
    static_assert(is_valid_metric_name("a:b_c"));
    static_assert(is_valid_metric_name("_x"));
    static_assert(is_valid_metric_name(":x"));
    static_assert(is_valid_metric_name("X9"));
    static_assert(!is_valid_metric_name(""));
    static_assert(!is_valid_metric_name("9x"));
    static_assert(!is_valid_metric_name("a-b"));
    static_assert(!is_valid_metric_name("a.b"));
    static_assert(!is_valid_metric_name("a b"));
    static_assert(!is_valid_metric_name("\xC3\xA9"));
}

TEST(MetricNamesTest, LabelNames) {
    static_assert(is_valid_label_name("method"));
    static_assert(is_valid_label_name("_x"));
    static_assert(is_valid_label_name("le")); // reserved only for histograms, checked there
    static_assert(is_valid_label_name("A_1"));
    static_assert(!is_valid_label_name(""));
    static_assert(!is_valid_label_name("__name__"));
    static_assert(!is_valid_label_name("1a"));
    static_assert(!is_valid_label_name("a:b"));
    static_assert(!is_valid_label_name("a-b"));
}

TEST(MetricTypeTest, Names) {
    EXPECT_EQ(to_string(MetricType::counter), "counter");
    EXPECT_EQ(to_string(MetricType::gauge), "gauge");
    EXPECT_EQ(to_string(MetricType::histogram), "histogram");
}

TEST(RegistryTest, SameDefinitionReturnsTheSameMetric) {
    Registry registry;
    Counter& first = registry.counter("jobs_total", "Jobs.");
    Counter& second = registry.counter("jobs_total", "Jobs.");
    EXPECT_EQ(&first, &second);
    first.inc(3);
    EXPECT_EQ(second.value(), 3U);

    Gauge& gauge = registry.gauge("queue_length", "");
    EXPECT_EQ(&gauge, &registry.gauge("queue_length", ""));
    Histogram& histogram = registry.histogram("latency_seconds", "Latency.");
    EXPECT_EQ(&histogram, &registry.histogram("latency_seconds", "Latency.", kDefaultBuckets));
    EXPECT_EQ(registry.size(), 3U);

    // A metric without labels is a family without label names.
    Family<Counter>& family = registry.counter_family("jobs_total", "Jobs.", {});
    EXPECT_EQ(&family.with({}), &first);
}

TEST(RegistryTest, FamiliesCreateSeriesOnFirstUse) {
    Registry registry;
    Family<Counter>& responses =
        registry.counter_family("responses_total", "Responses.", {"method", "code"});
    EXPECT_EQ(responses.name(), "responses_total");
    EXPECT_EQ(responses.help(), "Responses.");
    EXPECT_EQ(responses.type(), MetricType::counter);
    ASSERT_EQ(responses.label_names().size(), 2U);
    EXPECT_EQ(responses.label_names()[1], "code");
    EXPECT_TRUE(responses.bounds().empty());
    EXPECT_EQ(responses.size(), 0U);

    Counter& get_ok = responses.with({"GET", "200"});
    get_ok.inc();
    responses.with({"GET", "404"}).inc(2);
    const std::array<std::string_view, 2> values{"GET", "200"};
    EXPECT_EQ(&responses.with(values), &get_ok);
    std::string dynamic = "GE";
    dynamic += 'T';
    EXPECT_EQ(&responses.with({dynamic, "200"}), &get_ok); // values are compared, not pointers
    EXPECT_EQ(responses.size(), 2U);
    EXPECT_EQ(&registry.counter_family("responses_total", "Responses.", {"method", "code"}),
              &responses);
}

TEST(RegistryTest, ForEachVisitsInOrder) {
    Registry registry;
    Family<Gauge>& temperatures = registry.gauge_family("temperature", "", {"room"});
    temperatures.with({"kitchen"}).set(21.5);
    temperatures.with({"attic"}).set(15.0);
    temperatures.with({""}).set(0.0); // an empty value is a value
    static_cast<void>(registry.counter("b_total", ""));
    static_cast<void>(registry.counter("a_total", ""));

    std::vector<std::string> rooms;
    temperatures.for_each([&](std::span<const std::string> labels, const Gauge&) {
        ASSERT_EQ(labels.size(), 1U);
        rooms.push_back(labels[0]);
    });
    EXPECT_EQ(rooms, (std::vector<std::string>{"", "attic", "kitchen"}));

    std::vector<std::string> names;
    registry.for_each([&](const detail::FamilyBase& family) { names.emplace_back(family.name()); });
    EXPECT_EQ(names, (std::vector<std::string>{"a_total", "b_total", "temperature"}));
}

TEST(RegistryTest, HistogramFamiliesShareBounds) {
    Registry registry;
    const std::vector<double> bounds = exponential_buckets(1.0, 2.0, 4);
    Family<Histogram>& sizes = registry.histogram_family("size_bytes", "Sizes.", {"kind"}, bounds);
    EXPECT_TRUE(std::ranges::equal(sizes.bounds(), bounds));
    Histogram& small = sizes.with({"small"});
    EXPECT_TRUE(std::ranges::equal(small.bounds(), bounds));
    small.observe(3.0); // bounds 1, 2, 4, 8: the "le 4" bucket
    EXPECT_EQ(small.snapshot().cumulative, (std::vector<std::uint64_t>{0, 0, 1, 1, 1}));
}

TEST(RegistryTest, MisuseIsFatal) {
    Registry registry;
    static_cast<void>(registry.counter("jobs_total", "Jobs."));
    static_cast<void>(registry.histogram_family("latency", "", {"route"}));

    EXPECT_DEATH_IF_SUPPORTED(static_cast<void>(registry.counter("", "")),
                              "invalid metric name ''");
    EXPECT_DEATH_IF_SUPPORTED(static_cast<void>(registry.gauge("dx.queue", "")),
                              "invalid metric name 'dx.queue'");
    EXPECT_DEATH_IF_SUPPORTED(static_cast<void>(registry.counter_family("x", "", {"__reserved"})),
                              "'x' has an invalid label name '__reserved'");
    EXPECT_DEATH_IF_SUPPORTED(static_cast<void>(registry.counter_family("x", "", {"a", "b", "a"})),
                              "'x' repeats the label name 'a'");
    EXPECT_DEATH_IF_SUPPORTED(static_cast<void>(registry.histogram_family("y", "", {"le"})),
                              "histogram 'y' cannot have the label 'le'");
    constexpr std::array<double, 2> kBad{1.0, 1.0};
    EXPECT_DEATH_IF_SUPPORTED(static_cast<void>(registry.histogram("z", "", kBad)),
                              "histogram 'z' needs finite, strictly increasing bounds");

    // Conflicting redefinitions: type, help, labels, bounds.
    EXPECT_DEATH_IF_SUPPORTED(static_cast<void>(registry.gauge("jobs_total", "Jobs.")),
                              "'jobs_total' is already registered with a different definition");
    EXPECT_DEATH_IF_SUPPORTED(static_cast<void>(registry.counter("jobs_total", "Other help.")),
                              "already registered");
    EXPECT_DEATH_IF_SUPPORTED(
        static_cast<void>(registry.counter_family("jobs_total", "Jobs.", {"kind"})),
        "already registered");
    EXPECT_DEATH_IF_SUPPORTED(static_cast<void>(registry.histogram_family("latency", "", {"route"},
                                                                          linear_buckets(1, 1, 3))),
                              "already registered");

    Family<Counter>& family = registry.counter_family("pairs_total", "", {"a", "b"});
    EXPECT_DEATH_IF_SUPPORTED(static_cast<void>(family.with({"only one"})),
                              "'pairs_total' takes 2 label values, got 1");
    EXPECT_DEATH_IF_SUPPORTED(static_cast<void>(family.with({"1", "2", "3"})),
                              "takes 2 label values, got 3");
}

TEST(RegistryTest, ConcurrentRegistrationAndLookup) {
    constexpr int kThreads = 8;
    constexpr int kRounds = 2000;
    Registry registry;
    std::vector<Counter*> seen(kThreads);
    {
        std::vector<test::JoiningThread> threads;
        for (int t = 0; t < kThreads; ++t) {
            threads.emplace_back([&, t] {
                for (int i = 0; i < kRounds; ++i) {
                    Family<Counter>& family =
                        registry.counter_family("events_total", "Events.", {"kind"});
                    family.with({i % 2 == 0 ? "even" : "odd"}).inc();
                    seen[static_cast<std::size_t>(t)] = &family.with({"even"});
                }
            });
        }
    }
    Family<Counter>& family = registry.counter_family("events_total", "Events.", {"kind"});
    EXPECT_EQ(family.size(), 2U);
    EXPECT_EQ(family.with({"even"}).value() + family.with({"odd"}).value(),
              std::uint64_t{kThreads} * kRounds);
    for (Counter* counter : seen) {
        EXPECT_EQ(counter, &family.with({"even"}));
    }
}

TEST(DefaultRegistryTest, IsOneInstance) {
    Registry& registry = default_registry();
    EXPECT_EQ(&registry, &default_registry());
    Counter& counter = registry.counter("degitx_test_default_registry_total", "");
    counter.inc();
    EXPECT_GE(default_registry().counter("degitx_test_default_registry_total", "").value(), 1U);
}

} // namespace
} // namespace degitx::metrics
