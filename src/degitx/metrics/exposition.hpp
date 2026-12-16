#pragma once

// Exposition: a Registry as Prometheus text or as a JSON snapshot.
//
//   http_reply(200, metrics::kPrometheusContentType, metrics::write_prometheus(registry));
//   std::string snapshot = metrics::write_json(registry, {.indent = 2});
//
// Prometheus text format 0.0.4:
//   # HELP dx_http_responses_total HTTP responses.
//   # TYPE dx_http_responses_total counter
//   dx_http_responses_total{method="GET",code="200"} 1027
//   dx_request_seconds_bucket{le="0.005"} 3        histograms: cumulative buckets with "le",
//   dx_request_seconds_bucket{le="+Inf"} 7         then _sum and _count
//   dx_request_seconds_sum 0.734
//   dx_request_seconds_count 7
// Families are ordered by name and series by label values, so output is stable. Families
// without series are left out. Label values and help text are escaped ('\\', '"', newline) and
// invalid UTF-8 in them is replaced by U+FFFD, so untrusted label values cannot break the page.
// Gauge values that are not finite are written NaN, +Inf, -Inf.
//
// JSON: one object member per family, including families without series:
//   {"dx_http_responses_total": {"type": "counter", "help": "HTTP responses.",
//     "series": [{"labels": {"method": "GET", "code": "200"}, "value": 1027}]},
//    "dx_request_seconds": {"type": "histogram", "help": "Request latency.",
//     "series": [{"labels": {}, "count": 7, "sum": 0.734,
//                 "buckets": [{"le": 0.005, "count": 3}, ...]}]}}
// Histogram buckets are cumulative and leave out +Inf (it equals "count"). Values that are not
// finite are null, as JSON has no NaN or infinity.
//
// Thread-safety: as Registry::for_each; metrics may be updated meanwhile (the output is not one
// instant across series).

#include <degitx/core/export.hpp>
#include <degitx/json/writer.hpp>
#include <degitx/metrics/registry.hpp>

#include <string>
#include <string_view>

namespace degitx::metrics {

// The Content-Type of the Prometheus text format.
inline constexpr std::string_view kPrometheusContentType =
    "text/plain; version=0.0.4; charset=utf-8";

// Appends the Prometheus text of every family to `out`.
DEGITX_API void write_prometheus(std::string& out, const Registry& registry);
[[nodiscard]] DEGITX_API std::string write_prometheus(const Registry& registry);

// Appends the JSON snapshot to `out`.
DEGITX_API void write_json(std::string& out, const Registry& registry,
                           const json::WriteOptions& options = {});
[[nodiscard]] DEGITX_API std::string write_json(const Registry& registry,
                                                const json::WriteOptions& options = {});

} // namespace degitx::metrics
