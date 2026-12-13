#include <degitx/core/utf8.hpp>
#include <degitx/json/parse.hpp>
#include <degitx/json/value.hpp>
#include <degitx/metrics/exposition.hpp>

#include <gtest/gtest.h>

#include <array>
#include <limits>
#include <string>
#include <string_view>

namespace degitx::metrics {
namespace {

constexpr double kInf = std::numeric_limits<double>::infinity();

TEST(PrometheusTest, EmptyRegistry) {
    const Registry registry;
    EXPECT_EQ(write_prometheus(registry), "");
    EXPECT_EQ(write_json(registry), "{}");
}

TEST(PrometheusTest, AllTypes) {
    Registry registry;
    registry.counter("dx_jobs_total", "Jobs started.").inc(7);
    Family<Counter>& responses =
        registry.counter_family("dx_responses_total", "HTTP responses.", {"method", "code"});
    responses.with({"POST", "201"}).inc();
    responses.with({"GET", "200"}).inc(1027);
    registry.gauge("dx_queue_length", "").set(3.5);
    constexpr std::array<double, 3> kBounds{0.1, 1.0, 2.5};
    Histogram& latency = registry.histogram("dx_request_seconds", "Request latency.", kBounds);
    latency.observe(0.05);
    latency.observe(0.1);
    latency.observe(2.0);
    latency.observe(30.0);
    Family<Histogram>& sizes =
        registry.histogram_family("dx_size_bytes", "Sizes.", {"kind"}, std::span<const double>{});
    sizes.with({"feed"}).observe(1e6);

    EXPECT_EQ(write_prometheus(registry),
              "# HELP dx_jobs_total Jobs started.\n"
              "# TYPE dx_jobs_total counter\n"
              "dx_jobs_total 7\n"
              "# TYPE dx_queue_length gauge\n"
              "dx_queue_length 3.5\n"
              "# HELP dx_request_seconds Request latency.\n"
              "# TYPE dx_request_seconds histogram\n"
              "dx_request_seconds_bucket{le=\"0.1\"} 2\n"
              "dx_request_seconds_bucket{le=\"1\"} 2\n"
              "dx_request_seconds_bucket{le=\"2.5\"} 3\n"
              "dx_request_seconds_bucket{le=\"+Inf\"} 4\n"
              "dx_request_seconds_sum 32.15\n"
              "dx_request_seconds_count 4\n"
              "# HELP dx_responses_total HTTP responses.\n"
              "# TYPE dx_responses_total counter\n"
              "dx_responses_total{method=\"GET\",code=\"200\"} 1027\n"
              "dx_responses_total{method=\"POST\",code=\"201\"} 1\n"
              "# HELP dx_size_bytes Sizes.\n"
              "# TYPE dx_size_bytes histogram\n"
              "dx_size_bytes_bucket{kind=\"feed\",le=\"+Inf\"} 1\n"
              "dx_size_bytes_sum{kind=\"feed\"} 1e+06\n" // shortest round-trip form
              "dx_size_bytes_count{kind=\"feed\"} 1\n");
}

TEST(PrometheusTest, FamiliesWithoutSeriesAreLeftOut) {
    Registry registry;
    static_cast<void>(registry.counter_family("unused_total", "Never used.", {"kind"}));
    EXPECT_EQ(write_prometheus(registry), "");
    EXPECT_EQ(write_json(registry),
              R"({"unused_total":{"type":"counter","help":"Never used.","series":[]}})");
}

TEST(PrometheusTest, GaugeSpecialValues) {
    Registry registry;
    Family<Gauge>& gauges = registry.gauge_family("g", "", {"v"});
    gauges.with({"a"}).set(std::numeric_limits<double>::quiet_NaN());
    gauges.with({"b"}).set(kInf);
    gauges.with({"c"}).set(-kInf);
    gauges.with({"d"}).set(-0.25);
    gauges.with({"e"}).set(1e21);
    gauges.with({"f"}).set(123456789.0);
    EXPECT_EQ(write_prometheus(registry), "# TYPE g gauge\n"
                                          "g{v=\"a\"} NaN\n"
                                          "g{v=\"b\"} +Inf\n"
                                          "g{v=\"c\"} -Inf\n"
                                          "g{v=\"d\"} -0.25\n"
                                          "g{v=\"e\"} 1e+21\n"
                                          "g{v=\"f\"} 123456789\n");
    EXPECT_EQ(write_json(registry),
              R"({"g":{"type":"gauge","help":"","series":[)"
              R"({"labels":{"v":"a"},"value":null},{"labels":{"v":"b"},"value":null},)"
              R"({"labels":{"v":"c"},"value":null},{"labels":{"v":"d"},"value":-0.25},)"
              R"({"labels":{"v":"e"},"value":1e+21},{"labels":{"v":"f"},"value":123456789.0}]}})");
}

TEST(PrometheusTest, EscapesLabelValuesAndHelp) {
    Registry registry;
    Family<Counter>& family =
        registry.counter_family("feeds_total", "Feeds\\sources \"quoted\"\nsecond line", {"title"});
    family.with({"a \"b\" \\c\nd\re"}).inc();
    family.with({"bad \xFF utf-8 \xC3"}).inc();
    family.with({"} 1\nfake_metric 2"}).inc(); // an injection attempt stays one label value
    const std::string text = write_prometheus(registry);
    EXPECT_EQ(text, "# HELP feeds_total Feeds\\\\sources \"quoted\"\\nsecond line\n"
                    "# TYPE feeds_total counter\n"
                    "feeds_total{title=\"a \\\"b\\\" \\\\c\\nd\re\"} 1\n"
                    "feeds_total{title=\"bad \xEF\xBF\xBD utf-8 \xEF\xBF\xBD\"} 1\n"
                    "feeds_total{title=\"} 1\\nfake_metric 2\"} 1\n");
    EXPECT_TRUE(utf8_is_valid(text));
}

TEST(JsonSnapshotTest, AllTypes) {
    Registry registry;
    registry.counter_family("c_total", "Count.", {"k"}).with({"x\"y"}).inc(5);
    constexpr std::array<double, 2> kBounds{0.5, 1.0};
    Histogram& histogram = registry.histogram("h_seconds", "", kBounds);
    histogram.observe(0.25);
    histogram.observe(0.75);
    histogram.observe(5.0);
    const std::string text = write_json(registry);
    EXPECT_EQ(text,
              R"({"c_total":{"type":"counter","help":"Count.","series":[)"
              R"({"labels":{"k":"x\"y"},"value":5}]},)"
              R"("h_seconds":{"type":"histogram","help":"","series":[{"labels":{},)"
              R"("count":3,"sum":6.0,"buckets":[{"le":0.5,"count":1},{"le":1.0,"count":2}]}]}})");

    Result<json::Value> parsed = json::parse(text);
    ASSERT_TRUE(parsed.has_value());
    EXPECT_EQ((*parsed)["c_total"]["series"][0]["labels"]["k"].get<std::string_view>(), "x\"y");
    EXPECT_EQ((*parsed)["h_seconds"]["series"][0]["count"].get<int>(), 3);
}

TEST(JsonSnapshotTest, PrettyAndSanitized) {
    Registry registry;
    registry.gauge_family("g", "", {"k"}).with({"\xFF"}).set(1.0);
    EXPECT_EQ(write_json(registry, {.indent = 1}), "{\n"
                                                   " \"g\": {\n"
                                                   "  \"type\": \"gauge\",\n"
                                                   "  \"help\": \"\",\n"
                                                   "  \"series\": [\n"
                                                   "   {\n"
                                                   "    \"labels\": {\n"
                                                   "     \"k\": \"\xEF\xBF\xBD\"\n"
                                                   "    },\n"
                                                   "    \"value\": 1.0\n"
                                                   "   }\n"
                                                   "  ]\n"
                                                   " }\n"
                                                   "}");
}

TEST(ExpositionTest, AppendsToExistingText) {
    Registry registry;
    registry.counter("a_total", "").inc();
    std::string out = "prefix\n";
    write_prometheus(out, registry);
    EXPECT_EQ(out, "prefix\n# TYPE a_total counter\na_total 1\n");
    out = "[";
    write_json(out, registry);
    EXPECT_EQ(out,
              R"([{"a_total":{"type":"counter","help":"","series":[{"labels":{},"value":1}]}})");
    EXPECT_EQ(kPrometheusContentType, "text/plain; version=0.0.4; charset=utf-8");
}

} // namespace
} // namespace degitx::metrics
