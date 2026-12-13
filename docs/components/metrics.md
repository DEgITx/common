# degitx::metrics

Counters, gauges and histograms updated with lock-free atomics, a registry of named families
with labels, and exposition as Prometheus text or a JSON snapshot.
Design decisions: [ADR 0005](../adr/0005-metrics.md).

| Header | Contents |
|---|---|
| `metric.hpp` | `Counter`, `Gauge`, `Histogram`, `HistogramSnapshot`, `kDefaultBuckets`, `valid_buckets`, `linear_buckets`, `exponential_buckets` |
| `registry.hpp` | `MetricType`, `is_valid_metric_name`, `is_valid_label_name`, `Family<T>`, `Registry`, `default_registry` |
| `exposition.hpp` | `write_prometheus`, `write_json`, `kPrometheusContentType` |
| `metrics.hpp` | all of the above |

## Usage

```cpp
// Once, where the subsystem starts: keep the references.
metrics::Registry& registry = metrics::default_registry();
metrics::Counter& fetched = registry.counter("dx_items_fetched_total", "Items fetched.");
metrics::Family<metrics::Counter>& responses =
    registry.counter_family("dx_http_responses_total", "HTTP responses.", {"method", "code"});
metrics::Histogram& latency = registry.histogram("dx_fetch_seconds", "Fetch latency.");

// On the hot path: lock-free updates.
fetched.inc(items.size());
latency.observe(stopwatch.elapsed());            // a chrono duration, in seconds
responses.with({"GET", "200"}).inc();            // with() locks: cache it if it is hot

// GET /metrics
reply(200, metrics::kPrometheusContentType, metrics::write_prometheus(registry));
```

## Metrics

- **`Counter`**: an unsigned 64-bit count that only goes up; `inc(n = 1)` is one relaxed
  atomic add. It wraps after 2^64, which Prometheus reads as a reset.
- **`Gauge`**: a `double` that goes up and down: `set`, `add`, `sub`, `inc`, `dec`. `add` is a
  compare-and-swap loop (it also terminates on NaN, since it compares bit patterns).
- **`Histogram`**: fixed, finite, strictly increasing upper bounds plus an implicit `+Inf`
  bucket. A value equal to a bound falls into that bucket (Prometheus `le`).
  - `observe(double)` and `observe(duration)` (in seconds). NaN is ignored; infinities are
    counted (first or `+Inf` bucket) and added to the sum.
  - `snapshot()` gives cumulative counts, the count and the sum. The count is the `+Inf`
    bucket, so it always matches the buckets; the sum may lag by observations in progress.
  - Bounds: `kDefaultBuckets` (5 ms … 10 s, the Prometheus default), `linear_buckets`,
    `exponential_buckets`; invalid bounds are `DEGITX_CHECK`.
- All metrics can be used without a registry (e.g. a private counter shown elsewhere); they are
  not copyable or movable, since other threads hold references to them.

## Registry and families

- A **family** is one metric name, help text, type and a fixed list of label names (and the
  bounds, for histograms). A **series** is one list of label values: a `Counter`, `Gauge` or
  `Histogram`, created by `with({...})` on first use.
- `counter(name, help)`, `gauge`, `histogram` are families without labels.
- **Registering again with the same definition returns the existing family**, so every module
  declares what it uses. A different definition (type, help, label names, bounds) for the same
  name is `DEGITX_CHECK`, as are invalid names:
  - metric names `[a-zA-Z_:][a-zA-Z0-9_:]*`;
  - label names `[a-zA-Z_][a-zA-Z0-9_]*`, not starting with `__`, distinct, and not `le` in a
    histogram;
  - the number of label values passed to `with` must match the label names.
- **Label values are any text**, including untrusted input; exposition escapes them.
- **Cardinality**: every distinct value list lives as long as the registry. Use small known
  sets (methods, status codes, source kinds), never ids, URLs or addresses.
- **Lifetime**: nothing is ever removed, so references stay valid as long as the registry.
  `default_registry()` is never destroyed, so metrics can be updated from static destructors
  and threads that outlive `main`.
- **Thread-safety**: registration and `with()` take a mutex (a `std::map` search by label
  values); metric updates are lock-free. `Registry::for_each` and `Family::for_each` visit in
  name / label order under the lock.

## Exposition

- **`write_prometheus`**: text format 0.0.4, served as `kPrometheusContentType`.
  - Families sorted by name, series by label values: the output is stable.
  - `# HELP` (when the help text is not empty), `# TYPE`, then the samples. Families without
    series are left out.
  - Histograms: cumulative `_bucket` lines with `le` (the bounds in shortest form, then
    `+Inf`), `_sum`, `_count`.
  - Numbers: integers in decimal; doubles in the shortest form that reads back exactly
    (`0.25`, `1e+21`), and `NaN`, `+Inf`, `-Inf`.
  - Label values escape `\`, `"` and newline; help text escapes `\` and newline. Invalid UTF-8
    becomes U+FFFD. A label value cannot add lines or labels.
- **`write_json`**: one member per family (families without series included), with `type`,
  `help` and `series`. A series has `labels` (an object) and `value`, or for histograms
  `count`, `sum` and cumulative `buckets` (`[{"le": 0.005, "count": 3}, ...]`, without `+Inf`).
  Values that are not finite are `null`. `json::WriteOptions` selects pretty output.
- Both keep the registry locked while writing (each family in turn): registration waits,
  metric updates do not. A page is not one instant across series.

## Verification

- **Tests:** `tests/metrics/` (GTest).
  - Counter wrap-around, gauge arithmetic and NaN, histogram bucket edges (equal to a bound,
    below the first, above the last, infinities, NaN), empty bounds, durations, invalid bounds.
  - Bucket helpers including overflow.
  - Name rules, idempotent registration, every kind of conflicting definition and misuse
    (death tests), ordering of families and series, histogram families.
  - Concurrent updates (no lost increments) and concurrent registration and lookup.
  - Exact Prometheus and JSON output for every type, special values, escaping, invalid UTF-8,
    a label value that tries to inject a sample, appending to existing text.
- **Fuzz target `metrics`:** for any help text and label value, the Prometheus page is valid
  UTF-8 with exactly the expected lines, the label value reads back (unescaped) as the
  sanitized input, and the JSON snapshot parses and returns it.
- **Benchmarks:** `bench/metrics/metrics_bench.cpp` (below).

## Performance

MSVC release, Windows x64 (20 logical CPUs), medians of 5 runs. With N threads every thread
updates the *same* metric; the time is wall time divided by all updates of all threads (the
inverse of total throughput), so one thread's update takes about N times as long.

| Benchmark | 1 thread | 2 threads | 4 threads | 8 threads |
|---|---|---|---|---|
| `Counter::inc` | 3.9 ns | 17.8 ns | 38 ns | 81 ns |
| `Gauge::add` (CAS loop) | 9.0 ns | 61 ns | 149 ns | 319 ns |
| `Histogram::observe` (11 buckets) | 8.9 ns | 86 ns | 249 ns | 556 ns |

| Benchmark | Time |
|---|---|
| `Family::with` (2 labels, 8 series) | 49 ns |
| `write_prometheus`, 10 counters + 10 histograms | 9.2 µs (670 MiB/s) |
| `write_prometheus`, 1000 counters + 1000 histograms | 1.0 ms (620 MiB/s) |
| `write_json`, 1000 counters + 1000 histograms | 1.1 ms (280 MiB/s) |

- Uncontended updates cost a few nanoseconds: metrics can sit on any hot path.
- Contention is the cost of moving one cache line between cores. `Counter` holds up best
  (one atomic add); the compare-and-swap loops of `Gauge::add` and the histogram sum retry
  under contention. A metric updated continuously by many threads (per packet in a
  multi-threaded reactor) should be per thread and summed, or wait for sharded counters.
- Cache what `with()` returns: the lookup is ten times the cost of an update.
- A scrape of a few thousand series takes about a millisecond.

## Not yet

- **Callback gauges** evaluated at scrape time (queue sizes, database size) — set a gauge
  periodically meanwhile.
- **Process metrics** (CPU time, resident memory, open files, start time).
- **Series removal** — needs handles instead of references.
- **Summaries** (quantiles) and **OpenMetrics** output with exemplars.
- **Sharded counters** for heavily contended hot paths (see the numbers above).
